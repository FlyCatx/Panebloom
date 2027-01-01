#pragma once
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace dw::calc {
inline std::string Number(double x) {
  if(!std::isfinite(x)) throw std::domain_error("domain");
  char b[64];
  auto result=std::to_chars(b,b+64,x==0?0:x);
  return std::string(b,result.ptr);
}
inline std::string Digits(uint64_t x,int base) {
  char b[66];auto end=std::to_chars(b,b+66,x,base).ptr;
  for(auto p=b;p<end;++p) if(*p>='a') *p=char(*p-'a'+'A');
  return std::string(b,end);
}
inline uint64_t Integer(const std::string& s,int base) {
  uint64_t n=0;auto result=std::from_chars(s.data(),s.data()+s.size(),n,base);
  if(result.ec!=std::errc{} || result.ptr!=s.data()+s.size()) throw std::domain_error("integer");
  return n;
}
inline uint64_t Binary(uint64_t a,uint64_t b,const std::string& key) {
  if(key=="+")return a+b;
  if(key=="-")return a-b;
  if(key=="*")return a*b;
  if(key=="/" && b)return a/b;
  if(key=="mod" && b)return a%b;
  if(key=="AND")return a&b;
  if(key=="OR")return a|b;
  if(key=="XOR")return a^b;
  if(key=="NOR")return ~(a|b);
  if(key=="<<" && b<64)return a<<b;
  if(key==">>" && b<64)return a>>b;
  throw std::domain_error("operator");
}
class Expression {
  const char *pos_,*end_;
  bool take(char ch) {if(pos_==end_ || *pos_!=ch)return false;++pos_;return true;}
  double atom() {
    if(take('-'))return -atom();
    if(take('+'))return atom();
    double x=0;
    if(take('(')) {
      x=sum();if(!take(')')) throw std::domain_error("parenthesis");
    } else {
      auto token=std::from_chars(pos_,end_,x);
      if(token.ec!=std::errc{}) throw std::domain_error("number");
      pos_=token.ptr;
    }
    if(take('%'))x/=100;
    if(take('^'))x=std::pow(x,atom());
    return x;
  }
  double term() {
    double x=atom();
    for(;;) {
      if(take('*'))x*=atom();
      else if(take('/'))x/=atom();
      else return x;
    }
  }
  double sum() {
    double x=term();
    for(;;) {
      if(take('+'))x+=term();
      else if(take('-'))x-=term();
      else return x;
    }
  }
 public:
  double evaluate(const std::string& s) {
    if(s.size()>128)throw std::domain_error("length");
    pos_=s.data();end_=pos_+s.size();
    double x=sum();
    if(pos_!=end_ || !std::isfinite(x))throw std::domain_error("invalid");
    return x;
  }
};
inline double Convert(double n,int unit,bool reverse) {
  constexpr double ratios[]={1.8,3.280839895013123,2.204622621848776,0.621371192237334};
  const double offset=unit==0?32.:0.;
  return reverse?(n-offset)/ratios[unit]:n*ratios[unit]+offset;
}
struct Model {
  std::string entry="0",last,error,pending,normal="0",integer="0",rpnEntry="0";
  bool fresh=true,rpn=false,convert=false,reverse=false,rad=false,second=false;
  int mode=0,base=16,unit=0;
  uint64_t left=0;
  double memory=0;
  std::vector<double> stack;
  std::vector<std::pair<std::string,std::string>> history;
  double value()const {return Expression{}.evaluate(entry);}
  void change(int m,bool postfix,bool conversion) {
    auto current=[&]() -> std::string& {return mode==2?integer:rpn?rpnEntry:normal;};
    current()=entry;mode=m;rpn=m!=2&&postfix;convert=m!=2&&!rpn&&conversion;
    entry=current();fresh=true;last.clear();error.clear();
  }
  void save(std::string original,double x) {
    auto answer=Number(x);
    history.insert(history.begin(),{original,answer});
    if(history.size()>100)history.pop_back();
    last=original;entry=answer;fresh=true;
  }
  void bits(const std::string& key) {
    auto x=Integer(entry,base);
    if(key=="8进制"||key=="10进制"||key=="16进制") {
      base=std::stoi(key);entry=Digits(x,base);return;
    }
    if(key=="MSB")x^=uint64_t(1)<<63;
    else if(key=="LSB")x^=1;
    else if(key=="SHL")x<<=1;
    else if(key=="SHR")x>>=1;
    else if(key.starts_with("bit"))x^=uint64_t(1)<<std::stoi(key.substr(3));
    else if(key=="NOT")x=~x;
    else if(key=="NEG")x=0-x;
    else if(key=="RoL")x=std::rotl(x,1);
    else if(key=="RoR")x=std::rotr(x,1);
    else if(key=="flip8")x=((x&0xff00ff00ff00ff00ULL)>>8)|((x&0x00ff00ff00ff00ffULL)<<8);
    else if(key=="flip16")x=((x&0xffff0000ffff0000ULL)>>16)|((x&0x0000ffff0000ffffULL)<<16);
    else {
      if(!pending.empty() && (!fresh || key=="=")) x=Binary(left,x,pending);
      left=x;pending=key=="="?"":key;
    }
    entry=Digits(x,base);fresh=true;
  }
  void press(std::string key) {
    error.clear();
    try {run(key);} catch(const std::domain_error&) {error="invalid";fresh=true;}
  }
  void run(const std::string& key) {
    if(key=="AC") {entry="0";last.clear();fresh=true;if(rpn)stack.clear();if(mode==2)pending.clear();return;}
    if(key=="BS") {entry.pop_back();if(entry.empty())entry="0";fresh=false;return;}
    if(key=="Rad"||key=="Deg"){rad=!rad;return;}
    if(key=="2nd"){second=!second;return;}
    if((key.size()==1 && std::string("0123456789.ABCDEF(").find(key)!=std::string::npos)||key=="00"||key=="FF") {
      std::string next=(fresh||entry=="0")?(key=="."?"0.":key):entry+key;
      if(next.size()>126)throw std::domain_error("length");
      if(mode==2) next=Digits(Integer(next,base),base);
      entry=next;fresh=false;last.clear();return;
    }
    if(mode==2){bits(key);return;}
    const bool op=key=="+"||key=="-"||key=="*"||key=="/"||key=="^";
    if(!rpn && (op||key==")"||key=="EE")) {
      if(entry.size()>=126)throw std::domain_error("length");
      entry+=key=="EE"?"e":key;fresh=false;return;
    }
    if(key=="π"||key=="e"||key=="mr"||key=="Rand") {
      entry=Number(key=="π"?std::numbers::pi:key=="e"?std::numbers::e:key=="mr"?memory:double(std::rand())/RAND_MAX);
      fresh=true;return;
    }
    if(key=="%" && !rpn) {
      auto at=entry.find_last_of("+-*/");
      if(at!=std::string::npos && at>0 && entry[at-1]!='e' && entry[at-1]!='E') {
        auto lhs=entry.substr(0,at);
        auto fraction=Expression{}.evaluate(entry.substr(at+1))/100;
        if(entry[at]=='+'||entry[at]=='-') fraction*=Expression{}.evaluate(lhs);
        entry=lhs+entry[at]+Number(fraction);return;
      }
    }
    double x=value();
    if(rpn) {
      if(key=="=") {
        if(stack.size()==3)stack.erase(stack.begin());
        stack.push_back(x);fresh=true;return;
      }
      if(op||key=="drop"||key=="x↔y"||key=="R↓"||key=="R↑") {
        if(stack.empty())throw std::domain_error("stack");
        auto y=stack.back();
        if(op) {
          auto result=key=="+"?y+x:key=="-"?y-x:key=="*"?y*x:key=="/"?y/x:std::pow(y,x);
          save(Number(y)+" "+entry+" "+key,result);stack.pop_back();return;
        }
        if(key=="R↑") {y=stack.front();stack.erase(stack.begin());stack.push_back(x);}
        else {stack.pop_back();if(key=="R↓")stack.insert(stack.begin(),x);if(key=="x↔y")stack.push_back(x);}
        entry=Number(y);fresh=true;return;
      }
    }
    if(key=="="){save(entry,x);return;}
    if(key=="mc"){memory=0;return;}
    if(key=="m+"||key=="m-"){memory+=key=="m+"?x:-x;fresh=true;return;}
    const double angle=rad?1.:std::numbers::pi/180;
    if(key=="±")x=-x;
    else if(key=="%")x/=100;
    else if(key=="x²")x*=x;
    else if(key=="x³")x=x*x*x;
    else if(key=="√")x=std::sqrt(x);
    else if(key=="∛")x=std::cbrt(x);
    else if(key=="1/x")x=1/x;
    else if(key=="eˣ")x=std::exp(x);
    else if(key=="10ˣ")x=std::pow(10.,x);
    else if(key=="ln")x=std::log(x);
    else if(key=="log")x=std::log10(x);
    else if(key=="sin")x=std::sin(x*angle);
    else if(key=="cos")x=std::cos(x*angle);
    else if(key=="tan")x=std::tan(x*angle);
    else if(key=="asin")x=std::asin(x)/angle;
    else if(key=="acos")x=std::acos(x)/angle;
    else if(key=="atan")x=std::atan(x)/angle;
    else if(key=="sinh")x=std::sinh(x);
    else if(key=="cosh")x=std::cosh(x);
    else if(key=="tanh")x=std::tanh(x);
    else if(key=="x!" && x>=0 && x<=170 && std::floor(x)==x)x=std::tgamma(x+1);
    else if(key=="|x|")x=std::abs(x);
    else throw std::domain_error("unknown");
    save(key+"("+entry+")",x);
  }
};
}
