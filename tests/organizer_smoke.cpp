// 在隔离目录验证托管、异常恢复、同名冲突和退出重收，不访问用户桌面。
#include "content/organizer_store.h"
#include "layout/organizer_layout.h"
#include <iostream>
#define VERIFY(expr) if(!(expr)){std::cerr<<"Failed at "<<__LINE__<<'\n';return 1;}
// 固定上边向下扩展，跟踪同一个文件，而非下一帧相同格号的任意文件。
int OrganizerResizeKeepsDirection(){
  using namespace dw::organizer;
  auto start=BuildLayout(126,126,2,2,0,8,25);
  auto end=BuildLayout(126,193,2,3,0,8,25);
  auto previous=start.Image(2).y;
  VERIFY(previous==79.5 && end.Image(2).y==88.5)
  for(int ms=8;ms<=153;++ms){
    double t=1-std::pow(1-ms/153.,3);
    double y=InterpolateRect(start.Image(2),end.Image(2),t).y;
    VERIFY(std::abs(InterpolateRect(end.Image(2),start.Image(2),1-t).y-y)<1e-8)
    if(ms==8)std::cout<<"First frame "<<previous<<" -> "<<y<<std::endl;
    VERIFY(y>=previous && y<=88.5)
    previous=y;
  }
  auto mid=InterpolateRect(start.Image(2),end.Image(2),.44);
  VERIFY(InterpolateRect(mid,start.Image(2),0).y==mid.y)
  auto last=BuildLayout(126,126,2,2,20,9,25);
  VERIFY(last.first==6 && last.max_scroll==3 && last.Hit(32,50)==6)
  VERIFY(last.Hit(32,5)==-2 && last.Hit(0,50)==-1)
  for(int rows=1;rows<=16;++rows)for(int cols=1;cols<=16;++cols){
    auto grid=BuildLayout(cols*67.-8,rows*67.-8,cols,rows,0,4096,25);
    for(int i=0;i<rows*cols;++i){
      auto r=grid.Image(i);
      VERIFY(grid.Hit(r.x+r.width/2,r.y+r.height/2)==i)
    }
  }
  return 0;
}
int main(){
  VERIFY(OrganizerResizeKeepsDirection()==0)
  using namespace dw::organizer;
  auto data=fs::current_path()/("organizer-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
  auto desk=data/L"desktop",root=data/L"organizer";
  VERIFY(fs::create_directories(desk))
  auto file=desk/L"项目.txt";
  std::ofstream(file)<<"original";
  fs::create_directory(desk/L"folder");
  Store interleaved;
  for(int i=0;i<4096;++i)interleaved.entries.push_back({i%2?"a":"b",std::to_string(i),L"x"});
  auto order=interleaved.Indices("a");
  VERIFY(order.size()==2048 && order.front()==1 && order.back()==4095)
  interleaved.entries.erase(interleaved.entries.begin());
  order=interleaved.Indices("a");
  VERIFY(order.front()==0 && order.back()==4094)
  Store first;first.Load(root,desk);
  VERIFY(first.Add("a",file)&&first.Add("b",desk/L"folder")&&!fs::exists(file))
  VERIFY(!first.Add("b",root/L"items.tsv"))
  Store recovered;recovered.Load(root,desk);
  VERIFY(recovered.entries.size()==2)
  std::ofstream(file)<<"other";
  VERIFY(recovered.Sync([](auto id){return id=="b";}))
  VERIFY(fs::exists(desk/L"项目 (1).txt")&&!fs::exists(desk/L"folder"))
  std::string check;std::ifstream(file)>>check;VERIFY(check=="other")
  VERIFY(recovered.Sync([](auto){return true;},true)&&fs::exists(desk/L"folder"))
  Store next;next.Load(root,desk);
  VERIFY(next.Sync([](auto){return true;})&&!fs::exists(desk/L"folder"))
  VERIFY(next.Sync([](auto){return false;})&&fs::exists(desk/L"folder"))
  // 日志被占用时必须先失败，不允许已移动原件却保留可重新接管的记录。
  Store manual;manual.Load(root,desk);
  VERIFY(manual.Add("test",file))
  auto journal=CreateFileW((root/L"items.tsv").c_str(),GENERIC_READ,FILE_SHARE_READ,
                           nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
  VERIFY(journal!=INVALID_HANDLE_VALUE)
  VERIFY(!manual.RestoreOne(0) && !fs::exists(file) && manual.entries[0].box=="test")
  CloseHandle(journal);
  VERIFY(manual.RestoreOne(0) && fs::exists(file) && manual.entries.empty())
  VERIFY(manual.Add("test",file))
  manual.entries[0].box=":restore";
  VERIFY(manual.Save())
  Store interrupted;interrupted.Load(root,desk);
  VERIFY(interrupted.Sync([](auto){return true;}) && fs::exists(file) && interrupted.entries.empty())
  VERIFY(interrupted.Add("test",file))
  interrupted.entries[0].box=":restore";
  VERIFY(interrupted.Save() && interrupted.Release(interrupted.entries.front()))
  Store cleanup;cleanup.Load(root,desk);
  VERIFY(cleanup.Sync([](auto){return true;}) && fs::exists(file) && cleanup.entries.empty())
  dw::layout::Metrics m{};m.valid=true;m.columns=12;m.rows=8;m.pitch=100;m.gap=12;
  auto rect=dw::layout::CellRect(m,{1,1,{5,3}});
  VERIFY(rect.width==488&&rect.height==288)
  VERIFY(!dw::layout::Inside(m,{8,1,{5,3}}))
  std::cout<<"Organizer recovery, conflict, folder, exit, restart, grid OK\n";
}
