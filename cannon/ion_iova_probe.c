// SPDX-License-Identifier: GPL-2.0-only
/* Real CAM-domain mappings only; does not submit DMA to camera hardware. */
#define _GNU_SOURCE
#include <linux/cannon_ion.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static void check(int ok, const char *step)
{
	if (!ok) {
		fprintf(stderr, "FAIL %s: errno=%d (%s)\n",step,errno,strerror(errno));
		exit(1);
	}
}
static void put32(unsigned char *p,uint32_t v) { memcpy(p,&v,4); }
static int custom(int ion,unsigned char *p)
{
	struct cannon_ion_custom c={.cmd=1,.arg=(uintptr_t)p};
	return ioctl(ion,CION_CUSTOM,&c);
}
static uint64_t get_iova(int ion,int handle,unsigned int port,size_t size)
{
	_Alignas(8) unsigned char p[1024]={0};
	uint64_t address=0,length=0;
	put32(p,8); put32(p+8,handle); put32(p+16,port);
	check(custom(ion,p)==0,"GET_IOVA");
	memcpy(&address,p+40,8); memcpy(&length,p+48,8);
	check(address>=0x200000000ULL && address<0x300000000ULL,"actual CAM domain");
	check(length==size,"whole DMA buffer length");
	return address;
}
int main(void)
{
	int ion=open("/dev/ion",O_RDWR|O_CLOEXEC);
	check(ion>=0,"open");
	for (unsigned int heap=10;heap<=12;heap+=2)
		for (unsigned int cached=0;cached<2;cached++) {
			size_t size=cached?((15024000+4095)&~4095):8192;
			struct cannon_ion_allocation a={.len=size,.align=4096,
				.heap_id_mask=1U<<heap,.flags=cached};
			struct cannon_ion_fd shared, imported;
			struct cannon_ion_handle freed;
			_Alignas(8) unsigned char p[1024]={0};
			uint64_t address;
			int other;
			check(ioctl(ion,CION_ALLOC,&a)==0,"allocate");
			put32(p,1); put32(p+8,a.handle);
			strcpy((char *)p+16,"cannon-ion-iova-probe");
			check(custom(ion,p)==0,"set unique diagnostic name");
			address=get_iova(ion,a.handle,heap==10 ? 9<<5 : 2<<5,size);
			check(get_iova(ion,a.handle,2<<5,size)==address,"shared MDP domain");
			check(get_iova(ion,a.handle,9<<5,size)==address,"shared DIP domain");
			check(get_iova(ion,a.handle,(11<<5)|15,size)==address,"shared WPE/MFB domain");
			check(get_iova(ion,a.handle,16<<5,size)==address,"shared DIP/RAWA domain");
			check(get_iova(ion,a.handle,(13<<5)|6,size)==address,"stable across CAMSV/RAW");
			check(get_iova(ion,a.handle,17<<5,size)==address,"shared RAWA/RAWB domain");
			check(get_iova(ion,a.handle,(20<<5)|4,size)==address,"shared RSC read domain");
			check(get_iova(ion,a.handle,(20<<5)|5,size)==address,"shared RSC write domain");
			shared=(struct cannon_ion_fd){.handle=a.handle,.fd=-1};
			check(ioctl(ion,CION_SHARE,&shared)==0,"share");
			freed.handle=a.handle;
			check(ioctl(ion,CION_FREE,&freed)==0,"free all ION handles");
			usleep(600000);
			other=open("/dev/ion",O_RDWR|O_CLOEXEC);
			check(other>=0,"second client");
			imported=(struct cannon_ion_fd){.fd=shared.fd};
			check(ioctl(other,CION_IMPORT,&imported)==0,"import fd-only mapped buffer");
			check(get_iova(other,imported.handle,16<<5,size)==address,"fd-only IOVA lifetime");
			memset(p,0,sizeof(p));
			put32(p,8); put32(p+8,imported.handle); put32(p+16,16<<5);
			put32(p+20,1);
			errno=0;
			check(custom(other,p)==-1 && errno==EOPNOTSUPP,"reject secure request");
			put32(p+20,0); put32(p+28,0x100000);
			errno=0;
			check(custom(other,p)==-1 && errno==EOPNOTSUPP,"reject unsupported fixed range");
			put32(p+28,0); put32(p+16,0xffffffff);
			errno=0;
			check(custom(other,p)==-1 && errno==EOPNOTSUPP,"reject invalid port");
			put32(p+16,11<<5);
			errno=0;
			check(custom(other,p)==-1 && errno==EOPNOTSUPP,"reject unused LARB11 port");
			put32(p+16,(9<<5)|26);
			errno=0;
			check(custom(other,p)==-1 && errno==EOPNOTSUPP,"reject reserved LARB9 port");
			put32(p+16,16<<5); put32(p+8,0);
			errno=0;
			check(custom(other,p)==-1 && errno==EINVAL,"reject stale/invalid handle");
			freed.handle=imported.handle;
			check(ioctl(other,CION_FREE,&freed)==0,"free final import");
			close(shared.fd); close(other);
			printf("PASS CAM IOVA: heap=%u cached=%u size=%zu address=%#llx\n",
			       heap,cached,size,(unsigned long long)address);
		}
	for (unsigned int larb=22;larb<=23;larb++) {
		struct cannon_ion_allocation a={.len=8192,.align=4096,.heap_id_mask=1U<<10};
		struct cannon_ion_handle freed;
		_Alignas(8) unsigned char p[1024]={0};
		uint64_t address=0, length=0;
		uint32_t start=larb==22 ? 0x40000000U : 0x44000000U;
		check(ioctl(ion,CION_ALLOC,&a)==0,"allocate CCU");
		put32(p,8);put32(p+8,a.handle);put32(p+16,larb<<5);
		put32(p+24,1);put32(p+28,start);put32(p+32,start+0x4000000-1);
		check(custom(ion,p)==0,"CCU reserved range/coherent mapping");
		memcpy(&address,p+40,8);memcpy(&length,p+48,8);
		check(address>=0x200000000ULL+start &&
		      address+8192<=0x200000000ULL+start+0x4000000,"CCU dedicated IOVA");
		check(length==8192,"CCU length");
		put32(p+16,(larb==22?23:22)<<5);
		put32(p+28,0);put32(p+32,0);
		errno=0;
		check(custom(ion,p)==-1 && errno==EXDEV,"reject CCU cross-domain reuse");
		freed.handle=a.handle;
		check(ioctl(ion,CION_FREE,&freed)==0,"free CCU");
		printf("PASS CCU: larb=%u address=%#llx\n",larb,(unsigned long long)address);
	}
	close(ion);
	usleep(600000);
	puts("PASS CAM DMA: domain/length/reuse/import/fd-only lifetime and invalid requests");
	return 0;
}
