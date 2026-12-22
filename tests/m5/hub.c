/* Only open our virtual root hub. No scanner handle or transfers to physical devices. */
#define _WIN32_WINNT 0x0a00
#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <initguid.h>
#include <usbioctl.h>
#include <usbiodef.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
static HANDLE hub;
static LONG total,fail,super;
static DWORD endtime;
static DWORD WINAPI pollhub(void *arg){(void)arg;unsigned i=0;
 do {USB_NODE_CONNECTION_INFORMATION_EX_V2 x={0};x.ConnectionIndex=1+(i++%8);x.Length=sizeof(x);x.SupportedUsbProtocols.ul=7;DWORD got=0;
 if(!DeviceIoControl(hub,IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX_V2,&x,sizeof(x),&x,sizeof(x),&got,NULL)||got!=sizeof(x)||x.Length!=sizeof(x)||x.SupportedUsbProtocols.ul!=7){if(InterlockedIncrement(&fail)==1)printf("ioctl error %lu size=%lu\n",GetLastError(),got);return 1;}
 if(x.Flags.DeviceIsOperatingAtSuperSpeedOrHigher)InterlockedIncrement(&super);
 InterlockedIncrement(&total);if(i%8==0)Sleep(2);
 }while((LONG)(endtime-GetTickCount())>0);return 0;}
int main(int argc,char**argv){setbuf(stdout,NULL);int seconds=argc>1?atoi(argv[1]):5;
 HDEVINFO set=SetupDiGetClassDevsW(&GUID_DEVINTERFACE_USB_HUB,NULL,NULL,DIGCF_PRESENT|DIGCF_DEVICEINTERFACE);SP_DEVICE_INTERFACE_DATA id={sizeof(id)};
 for(int i=0;SetupDiEnumDeviceInterfaces(set,NULL,&GUID_DEVINTERFACE_USB_HUB,i,&id);i++){
 BYTE buf[2048];PSP_DEVICE_INTERFACE_DETAIL_DATA_W d=(void*)buf;d->cbSize=sizeof(*d);if(!SetupDiGetDeviceInterfaceDetailW(set,&id,d,sizeof(buf),NULL,NULL))continue;
 WCHAR name[1024];lstrcpynW(name,d->DevicePath,1024);CharUpperBuffW(name,lstrlenW(name));if(!wcsstr(name,L"ROOT_HUB30#BAMBUSCAN#"))continue;
 hub=CreateFileW(d->DevicePath,GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,NULL,OPEN_EXISTING,0,NULL);break;}
 if(!hub||hub==INVALID_HANDLE_VALUE){printf("no virtual BambuScan hub, error=%lu\n",GetLastError());return 2;}
 SetupDiDestroyDeviceInfoList(set);HANDLE th[3];endtime=GetTickCount()+seconds*1000;printf("starting %d s hub-only EX_V2 poll\n",seconds);
 for(int i=0;i<3;i++)th[i]=CreateThread(NULL,0,pollhub,NULL,0,NULL);
 for(int elapsed=1;;elapsed++){DWORD rc=WaitForMultipleObjects(3,th,TRUE,1000);if(elapsed%10==0||rc==WAIT_OBJECT_0)printf("t=%d requests=%ld superspeed=%ld errors=%ld\n",elapsed,total,super,fail);if(rc==WAIT_OBJECT_0)break;if(elapsed>seconds+5){puts("TIMEOUT");return 3;}}
 CloseHandle(hub);return fail||!total;}
