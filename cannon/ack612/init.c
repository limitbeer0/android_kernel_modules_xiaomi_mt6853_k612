/* Standalone Linux 6.12 diagnostic ramdisk PID 1; see PACKAGING.txt. */
#include <nolibc.h>
#include <linux/mount.h>

#define TAG "CANNON_GKI612_ANDROID_V1 "
#define DIR_FLAGS (O_RDONLY | O_DIRECTORY | O_CLOEXEC)
#define AT_DIR(fd, p) my_syscall4(__NR_openat, fd, p, DIR_FLAGS, 0)
#define LIST_MAX (64 * 1024)
#define LINE_MAX_BYTES 255
#define ATTR_MAX 4096

/* Raw Linux syscall convention throughout: negative errno, not libc's -1. */
static int node_stat(int dir, const char *path, int flags, struct statx *st)
{
	return sys_statx(dir, path, flags | AT_NO_AUTOMOUNT,
	                 STATX_TYPE | STATX_SIZE | STATX_INO, st);
}

/* Single-process, trusted initramfs. Inspect before open (never open a block
 * node even to stat it); pin the directory and reject symlinks at every level. */
static int checked_file(int dir, const char *name, int type, int maj, int min,
                        unsigned long long *size)
{
	struct statx a, b;
	int rc = node_stat(dir, name, AT_SYMLINK_NOFOLLOW, &a);
	if (rc < 0) return rc;
	if (S_ISLNK(a.stx_mode)) return -ELOOP;
	if ((a.stx_mode & S_IFMT) != type) return -EINVAL;
	if (type == S_IFCHR && (a.stx_rdev_major != (unsigned)maj ||
	                         a.stx_rdev_minor != (unsigned)min)) return -ENXIO;
	int flags = type == S_IFCHR ? O_WRONLY | O_NOCTTY : O_RDONLY;
	int fd = my_syscall4(__NR_openat, dir, name, flags | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0);
	if (fd < 0) return fd == -ENOENT ? -ESTALE : fd;
	rc = node_stat(fd, "", AT_EMPTY_PATH, &b);
	if (!rc && (a.stx_ino != b.stx_ino || a.stx_dev_major != b.stx_dev_major ||
	            a.stx_dev_minor != b.stx_dev_minor || a.stx_mode != b.stx_mode ||
	            a.stx_rdev_major != b.stx_rdev_major || a.stx_rdev_minor != b.stx_rdev_minor)) rc = -ESTALE;
	if (rc < 0) { sys_close(fd); return rc; }
	if (size) *size = b.stx_size;
	return fd;
}

static int kmsg = -1, console = -1, serial = -1, log_bad;

static int write_all(int fd, const char *s, int n)
{
	while (n) {
		long k = sys_write(fd, s, n);
		if (k == -EINTR) continue;
		if (k == -EAGAIN) {
			struct pollfd p = {fd, POLLOUT, 0};
			if (sys_poll(&p, 1, 200) > 0 && (p.revents & POLLOUT)) {
				k = sys_write(fd, s, n);
				if (k == -EINTR) continue;
			}
		}
		if (k <= 0) return k ? (int)k : -EIO;
		s += k; n -= k;
	}
	return 0;
}

/* One kmsg record per write, never one per printf fragment. Kernel silently
 * rate-limits this fd by default. Batch complete lines, then honor its stock
 * 10 records / 5s budget without changing any sysctl or printk policy. */
static char kbuf[992];
static int kn, records;
static void flush_kmsg(void)
{
	if (!kn) return;
	if (kmsg >= 0) {
		if (records == 10) { msleep(5100); records = 0; }
		if (write_all(kmsg, kbuf, kn) < 0) log_bad = 1;
		records++;
	}
	kn = 0;
}

/* Only %s and %d. Quote whitespace/control/backslash in externally named
 * fields so a partition label cannot forge another diagnostic line. */
static void message(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void message(const char *fmt, ...)
{
	char line[sizeof(kbuf)] = TAG;
	const char hex[] = "0123456789abcdef";
	int n = sizeof(TAG) - 1;
	va_list ap;
	va_start(ap, fmt);
	while (*fmt) {
		if (*fmt != '%') {
			if (n + 1 >= (int)sizeof(line)) goto large;
			line[n++] = *fmt++; continue;
		}
		fmt++;
		const char *v = *fmt == 'd' ? itoa(va_arg(ap, int)) : va_arg(ap, const char *);
		fmt++;
		while (*v) {
			unsigned char c = *v++;
			if (c > 32 && c < 127 && c != '\\') {
				if (n + 1 >= (int)sizeof(line)) goto large;
				line[n++] = c;
			} else {
				if (n + 4 >= (int)sizeof(line)) goto large;
				line[n++] = '\\'; line[n++] = 'x'; line[n++] = hex[c >> 4]; line[n++] = hex[c & 15];
			}
		}
	}
	goto emit;
large:
	log_bad = 1;
	strcpy(line, TAG "ERROR log-line-too-long"); n = strlen(line);
emit:
	va_end(ap);
	line[n++] = '\n';
	if (console >= 0 && write_all(console, line, n) < 0) log_bad = 1;
	if (serial >= 0 && write_all(serial, line, n) < 0) log_bad = 1;
	if (kn + n > (int)sizeof(kbuf)) flush_kmsg();
	memcpy(kbuf + kn, line, n); kn += n;
}

#ifdef STAGE1_HOST_TEST
/* Only the native fixture harness supplies these; never in the arm64 ELF. */
static long list_read(int, void *, size_t);
static long insert_module(int);
#else
#define list_read sys_read
static long insert_module(int fd) { return my_syscall3(__NR_finit_module, fd, "", 0); }
#endif

static int ascii_alnum(char c)
{
	return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

static int valid_module(const char *s, int n)
{
	if (n < 4 || memcmp(s+n-3, ".ko", 3) || (!ascii_alnum(*s) && *s != '_')) return 0;
	for (int i = 0; i < n; i++) {
		if (!ascii_alnum(s[i]) && s[i] != '_' && s[i] != '-' && s[i] != '.') return 0;
		if (i && s[i] == '.' && s[i-1] == '.') return 0;
	}
	return 1;
}

static int arm_recovery(void);
static int recovery_armed;
static char list[LIST_MAX+1]; /* .bss, not carried in the ramdisk payload */
static int load_modules(int root)
{
	int lib = my_syscall4(__NR_openat, root, "lib", DIR_FLAGS | O_NOFOLLOW, 0);
	int dir = lib, fd = -1, rc = 0, loaded = 0, n = 0;
	unsigned long long expected = 0;
	if (lib >= 0) {
		dir = my_syscall4(__NR_openat, lib, "modules", DIR_FLAGS | O_NOFOLLOW, 0);
		sys_close(lib);
	}
	if (dir >= 0) fd = checked_file(dir, "modules.load", S_IFREG, 0, 0, &expected);
	else fd = dir;
	if (fd == -ENOENT) { message("MODULES list=absent loaded=0"); goto done; }
	if (fd < 0) { rc=fd; message("MODULES list=open-error rc=%d", rc); goto done; }
	if (expected > LIST_MAX) { rc=-EFBIG; message("MODULES list=too-large rc=%d", rc); goto done; }
	/* Read to actual EOF, even after expected bytes. Never parse a prefix. */
	for (;;) {
		long r = list_read(fd, list+n, sizeof(list)-n);
		if (r == -EINTR) continue;
		if (r < 0) { rc=r; message("MODULES list=read-error rc=%d", rc); goto done; }
		if (!r) break;
		n += r;
		if (n > LIST_MAX) { rc=-EFBIG; message("MODULES list=too-large rc=%d", rc); goto done; }
	}
	if ((unsigned)n != expected) { rc=-EIO; message("MODULES list=size-mismatch expected=%d read=%d", (int)expected, n); goto done; }
	message("MODULES list=present bytes=%d", n);
	/* Pass 0 validates the complete manifest before pass 1 can call the kernel. */
	for (int pass = 0; pass <= 1; pass++) {
		for (int pos = 0, lineno = 1; pos < n; lineno++) {
			int start = pos;
			while (pos < n && list[pos] != '\n') pos++;
			int len = pos-start;
			if (len > LINE_MAX_BYTES) { rc=-ENAMETOOLONG; message("MODULES line=%d error=long-line rc=%d", lineno, rc); goto done; }
			if (pos < n) { pos++; if (len && list[start+len-1]=='\r') len--; }
			if (!len) continue;
			if (!valid_module(list+start, len)) { rc=-EINVAL; message("MODULES line=%d error=invalid-basename rc=%d", lineno, rc); goto done; }
			char name[LINE_MAX_BYTES+1]; memcpy(name,list+start,len); name[len]=0;
			if (!pass) {
				continue;
			}
			int mod = checked_file(dir, name, S_IFREG, 0, 0, NULL);
			if (mod < 0) { rc=mod; message("MODULE line=%d name=%s open_rc=%d finit_module=not-called", lineno, name, rc); goto done; }
			rc = insert_module(mod); sys_close(mod);
			message("MODULE line=%d name=%s finit_module_rc=%d errno=%d", lineno, name, rc, rc < 0 ? -rc : 0);
			if (rc && strcmp(name, "cannon_apusys_mdw.ko")) goto done;
            if (!strcmp(name, "ufs-mt6853.ko")) {
                for (int retry=0; retry<30; retry++) {
                    rc=arm_recovery();
                    if (!rc) break;
                    msleep(100);
                }
                message("RECOVERY barrier_rc=%d",rc); flush_kmsg();
                if (rc) goto done;
                recovery_armed=1;
            }
            rc=0;
            loaded++;
		}
	}
	message("MODULES loaded=%d", loaded);
done:
	if (fd >= 0) sys_close(fd);
	if (dir >= 0) sys_close(dir);
	return rc;
}

/* Functions below only traverse a freshly mounted, read-only sysfs. Class
 * links are intentional here, unlike module paths. No /dev/block or SCSI IO. */
static int read_fields(int dir, const char *file, char buf[ATTR_MAX+1])
{
	int fd = my_syscall4(__NR_openat, dir, file, O_RDONLY | O_CLOEXEC, 0);
	if (fd < 0) return fd;
	int n = 0, rc = 0;
	while (n <= ATTR_MAX) {
		long r = sys_read(fd, buf+n, ATTR_MAX+1-n);
		if (r == -EINTR) continue;
		if (r < 0) { rc=r; break; }
		if (!r) break;
		n += r;
	}
	sys_close(fd);
	if (rc < 0) return rc;
	if (n > ATTR_MAX) return -EOVERFLOW;
	if (!n) return -ENODATA;
	for (int i=0; i<n; i++) {
		if (!buf[i]) return -EBADMSG;
		if (buf[i]=='\n') buf[i]=0;
	}
	buf[n]=0;
	return n;
}

static char *field(char *buf, int n, const char *key)
{
	size_t k = strlen(key);
	for (char *p=buf; p<buf+n; p+=strlen(p)+1)
		if (!strncmp(p,key,k) && p[k]=='=') return p+k+1;
	return NULL;
}

static int digits(const char *s)
{
	if (!*s) return 0;
	for (;*s;s++) if (*s<'0' || *s>'9') return 0;
	return 1;
}

static int udc_entry(int sys, int dir, const char *name, int *count)
{
	(void)sys;
	int d = AT_DIR(dir, name);
	if (d<0) return d;
	char buf[ATTR_MAX+1]; int n=read_fields(d,"uevent",buf); sys_close(d);
	if (n<0) return n;
	char *type=field(buf,n,"USB_UDC_NAME");
	if (!type || !*type) return -ENODATA;
	if (!strcmp(type,"mtu3")) { message("MTU3_UDC name=%s driver=%s",name,type); (*count)++; }
	return 0;
}

static int block_entry(int sys, int dir, const char *name, int *count)
{
	char link[PATH_MAX+1], data[ATTR_MAX+1], driver[ATTR_MAX+1];
	long l=my_syscall4(__NR_readlinkat,dir,name,link,sizeof(link));
	if (l<0) return l;
	if (l>PATH_MAX) return -ENAMETOOLONG;
	link[l]=0;
	/* A native UFS LUN is a SCSI device underneath an exact hostN component.
	 * Never identify it from an sd* disk name or a partition label alone. */
	char *host=NULL;
	for (char *p=link; *p;) {
		char *end=strchr(p,'/'); if (end) *end=0;
		if (!strncmp(p,"host",4) && digits(p+4)) host=p;
		if (!end) break;
		p=end+1;
	}
	if (!host) return 0;
	int d=AT_DIR(dir,name); if (d<0) return d;
	int n=read_fields(d,"uevent",data); sys_close(d);
	if (n<0) return n;
	char *type=field(data,n,"DEVTYPE");
	if (!type || !*type) return -ENODATA;
	if (strcmp(type,"partition")) return 0;
	d=AT_DIR(sys,"class/scsi_host"); if (d<0) return d;
	int h=AT_DIR(d,host); sys_close(d); if (h<0) return h;
	int r=read_fields(h,"proc_name",driver); sys_close(h); if (r<0) return r;
	if (strcmp(driver,"ufshcd")) return 0;
	char *partno=field(data,n,"PARTN"), *label=field(data,n,"PARTNAME");
	if (!partno || !digits(partno)) return -ENODATA;
	message("UFS_PART name=%s host=%s partn=%s partname=%s",name,host,partno,label ? label : "<unset>");
	(*count)++;
	return 0;
}

typedef int (*visitor)(int, int, const char *, int *);
static int inventory(int sys, const char *cls, const char *tag, visitor visit)
{
	int dir = sys<0 ? sys : (int)AT_DIR(sys,cls);
	int count=0, rc=0;
	if (dir<0) { if (sys<0 || dir!=-ENOENT) rc=dir; goto summary; }
	union { struct linux_dirent64 align; char bytes[2048]; } entries;
	for (;;) {
		int n=sys_getdents64(dir,&entries.align,sizeof(entries));
		if (n==-EINTR) continue;
		if (n<0) { rc=n; break; }
		if (!n) break;
		for (int pos=0; pos<n;) {
			struct linux_dirent64 *e=(void *)(entries.bytes+pos);
			int off=__builtin_offsetof(struct linux_dirent64,d_name);
			if (n-pos<=off || e->d_reclen<=off || e->d_reclen>n-pos ||
			    strnlen(e->d_name,e->d_reclen-off)==(size_t)(e->d_reclen-off)) { rc=-EBADMSG; goto end; }
			pos+=e->d_reclen;
			if (!strcmp(e->d_name,".") || !strcmp(e->d_name,"..")) continue;
			int r=visit(sys,dir,e->d_name,&count);
			if (r<0) { message("%s name=%s inspection_rc=%d",tag,e->d_name,r); rc=r; }
		}
	}
end:
	sys_close(dir);
summary:
	if (rc<0) message("%s state=unknown observed=%d rc=%d",tag,count,rc);
	else message("%s state=%s count=%d",tag,count ? "present" : "absent",count);
	return rc;
}

/* Match the established Cannon Recovery route using only ramdisk syscalls.
 * Preserve the BCB payload and status, changing only its 32-byte command.
 */
static int arm_recovery(void)
{
	char path[] = "/sys/class/block/sdc2/uevent";
	char fields[ATTR_MAX+1], original[32], command[32] = "boot-recovery", verify[32];
	int fd = sys_open(path, O_RDONLY | O_CLOEXEC, 0);
	if (fd < 0) return fd;
	int n = sys_read(fd, fields, ATTR_MAX);
	sys_close(fd);
	if (n <= 0) return n ? n : -EIO;
	fields[n] = 0;
	for (int i = 0; i < n; i++) if (fields[i] == '\n') fields[i] = 0;
	char *label = field(fields, n, "PARTNAME");
	char *major = field(fields, n, "MAJOR"), *minor = field(fields, n, "MINOR");
	if (!label || strcmp(label, "misc") || !major || !minor) return -ENODEV;
	int r = sys_mknod("/dev/cannon-misc", S_IFBLK | 0600, makedev(atoi(major), atoi(minor)));
	if (r < 0 && r != -EEXIST) return r;
	fd = sys_open("/dev/cannon-misc", O_RDWR | O_CLOEXEC, 0);
	if (fd < 0) return fd;
	r = sys_read(fd, original, sizeof(original));
	if (r != sizeof(original)) { sys_close(fd); return -EIO; }
	message("RECOVERY previous_command=%s", original[0] ? "nonempty" : "empty");
	r = sys_lseek(fd, 0, SEEK_SET);
	if (!r) r = sys_write(fd, command, sizeof(command));
	if (r == sizeof(command)) r = sys_fsync(fd); else r = -EIO;
	if (!r) r = sys_lseek(fd, 0, SEEK_SET);
	if (!r) r = sys_read(fd, verify, sizeof(verify));
	sys_close(fd);
	return r == sizeof(verify) && !memcmp(command, verify, sizeof(verify)) ? 0 : -EIO;
}


int main(int argc, char **argv, char **envp)
{
    (void)argc;
    if (sys_getpid()!=1) return 125;
    kmsg=sys_open("/dev/kmsg",O_WRONLY|O_CLOEXEC,0);
    console=sys_open("/dev/console",O_WRONLY|O_CLOEXEC|O_NOCTTY,0);
    message("BEGIN"); flush_kmsg();
    struct utsname u;
    if (!sys_uname(&u)) message("UNAME release=%s",u.release);
    int pr=sys_mount("proc","/proc","proc",MS_NOSUID|MS_NODEV|MS_NOEXEC,NULL);
    int sr=sys_mount("sysfs","/sys","sysfs",MS_NOSUID|MS_NODEV|MS_NOEXEC,NULL);
    message("MOUNTS proc_rc=%d sysfs_rc=%d",pr,sr); flush_kmsg();
    int root=sys_open("/",DIR_FLAGS,0);
    int mr=load_modules(root);
    message("LOAD_COMPLETE rc=%d recovery_armed=%d",mr,recovery_armed); flush_kmsg();
    if (root>=0) sys_close(root);
    if (mr) {
        message("END action=reboot-recovery reason=module-error"); flush_kmsg();
        msleep(3000);
        sys_reboot(LINUX_REBOOT_MAGIC1,LINUX_REBOOT_MAGIC2,LINUX_REBOOT_CMD_RESTART2,"recovery");
        for (;;) sys_poll(NULL,0,-1);
    }
    int sys=sys_open("/sys",DIR_FLAGS,0);
    inventory(sys,"class/udc","MTU3_UDC",udc_entry);
    sys_close(sys);
    message("HANDOFF exec=/init"); flush_kmsg();
    /* Android first-stage init creates its own proc/sys mounts and /dev. */
    if (!pr) sys_umount2("/proc",0);
    if (!sr) sys_umount2("/sys",0);
    argv[0]="/init";
    int rc=sys_execve("/init",argv,envp);
    message("EXEC_FAILED rc=%d",rc);flush_kmsg();
    sys_reboot(LINUX_REBOOT_MAGIC1,LINUX_REBOOT_MAGIC2,LINUX_REBOOT_CMD_RESTART2,"recovery");
    for (;;) sys_poll(NULL,0,-1);
}
