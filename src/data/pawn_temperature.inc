// 采样线程持有用户态库与设备会话。仅从内置模块读取固定传感器，失败时保留缺测。
class PawnSensors {
  HMODULE lib_=nullptr;
  HANDLE cpu_=nullptr,gpu_=nullptr;
  decltype(&pawnio_open) open_=nullptr;
  decltype(&pawnio_load) load_=nullptr;
  decltype(&pawnio_execute) execute_=nullptr;
  decltype(&pawnio_close) close_=nullptr;
  ULONG64 location_[3]{};
  bool amd_=false;
  template<class T> void Bind(T& dest,const char* key){
    auto addr=GetProcAddress(lib_,key);
    static_assert(sizeof(dest)==sizeof(addr));
    std::memcpy(&dest,&addr,sizeof(dest));
  }
  // 每个会话只向驱动提交一个固定资源，由驱动检查签名。
  HANDLE Open(WORD id){
    auto resource=FindResourceW(lib_,MAKEINTRESOURCEW(id),RT_RCDATA);
    if(!resource)return nullptr;
    const auto bytes=SizeofResource(lib_,resource);
    auto ptr=static_cast<const UCHAR*>(LockResource(LoadResource(lib_,resource)));
    HANDLE h=nullptr;
    if(!ptr || !bytes || bytes>65536 || FAILED(open_(&h)))return nullptr;
    if(SUCCEEDED(load_(h,ptr,bytes)))return h;
    close_(h);return nullptr;
  }
  bool FindNvidia(){
    auto list=SetupDiGetClassDevsW(&GUID_DEVCLASS_DISPLAY,nullptr,nullptr,DIGCF_PRESENT);
    if(list==INVALID_HANDLE_VALUE)return false;
    SP_DEVINFO_DATA info{};info.cbSize=sizeof(info);
    unsigned found=0;
    for(DWORD i=0;SetupDiEnumDeviceInfo(list,i,&info);++i){
      wchar_t id[512]{};
      if(!SetupDiGetDeviceInstanceIdW(list,&info,id,512,nullptr) ||
          !std::wstring_view(id).starts_with(L"PCI\\VEN_10DE"))continue;
      DWORD bus=0,address=0;
      auto get=[&](DWORD key,DWORD& value){
        DWORD type=0;
        return SetupDiGetDeviceRegistryPropertyW(list,&info,key,&type,
          reinterpret_cast<PBYTE>(&value),sizeof(value),nullptr) && type==REG_DWORD;
      };
      if(!get(SPDRP_BUSNUMBER,bus) || !get(SPDRP_ADDRESS,address))continue;
      location_[0]=bus;location_[1]=HIWORD(address);location_[2]=LOWORD(address);
      ++found;
    }
    SetupDiDestroyDeviceInfoList(list);return found==1;
  }
  bool CpuValue(ULONG64 key,ULONG64& value){
    SIZE_T n=0;
    return SUCCEEDED(execute_(cpu_,amd_?"ioctl_read_smn":"ioctl_read_msr",&key,1,&value,1,&n)) && n==1;
  }
 public:
  PawnSensors(){
    auto file=path::ExecutablePath().parent_path()/L"PawnIOLib.dll";
    lib_=LoadLibraryExW(file.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!lib_)return;
    Bind(open_,"pawnio_open");Bind(close_,"pawnio_close");
    Bind(load_,"pawnio_load");Bind(execute_,"pawnio_execute");
    if(!open_ || !load_ || !execute_ || !close_)return;
    int cpuid[4]{};__cpuid(cpuid,0);
    amd_=cpuid[1]==0x68747541;
    if(amd_ || cpuid[1]==0x756e6547)cpu_=Open(amd_?7101:7102);
    gpu_=Open(7103);
    if(gpu_ && !FindNvidia()){close_(gpu_);gpu_=nullptr;}
  }
  ~PawnSensors(){
    if(cpu_)close_(cpu_);
    if(gpu_)close_(gpu_);
    if(lib_)FreeLibrary(lib_);
  }
  PawnSensors(const PawnSensors&)=delete;
  PawnSensors& operator=(const PawnSensors&)=delete;
  void Read(double& cpu,double& gpu){
    ULONG64 raw=0,target=0;
    double t=-1;
    if(cpu_ && amd_ && CpuValue(0x59800,raw)){
      t=double((raw>>21)&2047)*.125;
      if((raw&0x80000) || (raw&0x30000)==0x30000)t-=49;
    }else if(cpu_ && !amd_ && CpuValue(0x1a2,target) && CpuValue(0x1b1,raw) && (raw&0x80000000)){
      t=double((target>>16)&255)-double((raw>>16)&127);
    }
    if(t>0 && t<150)cpu=t;
    ULONG64 channels[6]{};SIZE_T n=0;
    if(gpu_ && SUCCEEDED(execute_(gpu_,"ioctl_read_thermal_registers",location_,3,channels,6,&n)) &&
       n==6 && (channels[0]&0x40000000)){
      const double hot=double(channels[0]&65535)/256.;
      if(hot>0 && hot<150)gpu=hot;
    }
  }
};
