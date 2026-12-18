#pragma once
#include <string>
#include <vector>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <cstdint>
#include <algorithm>
namespace bothy::utility {
enum class Error : uint8_t { None, MicrophoneOff, NoSd, SdFull, SdWrite, AudioBusy, AudioUnavailable, CaptureFailed, NetworkDisabled, NetworkTimeout, Busy, NoMemory, Invalid };
enum class SaveLocation : uint8_t { Flash, Sd, NoStorage, Invalid, Busy, Missing, NoSd, SdFull };

struct Entry{std::string name;uint32_t size=0;bool directory=false;};
// Private Bothy state is not a user document. Reject traversal, control bytes,
// FAT aliases and trailing dot/space before *any* storage operation.
inline bool userPath(const std::string& p){
 if(p.empty()||p.size()>240||p[0]!='/')return false;if(p=="/")return true;
 for(size_t a=1;a<p.size();){auto b=p.find('/',a);if(b==std::string::npos)b=p.size();
  auto n=p.substr(a,b-a);if(n.empty()||n=="."||n==".."||n.back()=='.'||n.back()==' ')return false;
  std::string lower;for(unsigned char c:n){if(c<32||c==127||c=='\\'||c==':'||c=='~'||c=='*'||c=='?'||c=='"'||c=='<'||c=='>'||c=='|')return false;lower+=char(std::tolower(c));}
  if(a==1&&lower=="bothy")return false;if(b==p.size())return true; a=b+1;
 }return false;
}
inline bool leap(int y){return y%4==0&&(y%100!=0||y%400==0);}
inline int days(int y,int m){static constexpr int d[]={31,28,31,30,31,30,31,31,30,31,30,31};return m>=1&&m<=12?d[m-1]+(m==2&&leap(y)):0;}
inline int weekday(int y,int m,int d){static constexpr int t[]={0,3,2,5,0,3,5,1,4,6,2,4};if(m<3)y--;return (y+y/4-y/100+y/400+t[m-1]+d)%7;}
struct Calc{
 std::string s;size_t p=0;unsigned depth=0;bool ok=true,deg=true;double ans=0;
 void ws(){while(p<s.size()&&std::isspace((unsigned char)s[p]))++p;}
 bool eat(char c){ws();if(p<s.size()&&s[p]==c){++p;return true;}return false;}
 double atom(){ws();if(++depth>24){ok=false;--depth;return 0;}double v=0;
  if(eat('(')){v=expr();if(!eat(')'))ok=false;}
  else if(p<s.size()&&std::isalpha((unsigned char)s[p])){
   size_t b=p;while(p<s.size()&&std::isalpha((unsigned char)s[p]))++p;auto f=s.substr(b,p-b);
   constexpr double pi=3.14159265358979323846;
   if(f=="pi")v=pi;else if(f=="e")v=std::exp(1.0);else if(f=="ans")v=ans;
   else if(eat('(')){double x=expr();if(!eat(')'))ok=false;double a=deg?x*pi/180:x;
    if(f=="sin")v=std::sin(a);else if(f=="cos")v=std::cos(a);else if(f=="tan")v=std::tan(a);
    else if(f=="sqrt")v=std::sqrt(x);else if(f=="ln")v=std::log(x);else if(f=="log")v=std::log10(x);else if(f=="abs")v=std::abs(x);else if(f=="exp")v=std::exp(x);else ok=false;
   }else ok=false;
  }else if(p<s.size()&&(std::isdigit((unsigned char)s[p])||s[p]=='.')){char* e=nullptr;v=std::strtod(s.c_str()+p,&e);if(e==s.c_str()+p)ok=false;else p=e-s.c_str();}
  else ok=false;--depth;return v;
 }
 double power(){if(++depth>24){ok=false;--depth;return 0;}double v=atom();if(ok&&eat('^'))v=std::pow(v,unary());--depth;return v;}
 double unary(){if(++depth>24){ok=false;--depth;return 0;}double v;if(eat('+'))v=unary();else if(eat('-'))v=-unary();else v=power();--depth;return v;}
 double product(){double v=unary();while(ok){if(eat('*'))v*=unary();else if(eat('/'))v/=unary();else break;}return v;}
 double expr(){double v=product();while(ok){if(eat('+'))v+=product();else if(eat('-'))v-=product();else break;}return v;}
 bool evaluate(const std::string& x,double& out){if(x.empty()||x.size()>128)return false;s=x;p=depth=0;ok=true;double v=expr();ws();if(!ok||p!=s.size()||!std::isfinite(v))return false;out=ans=v;return true;}
};
inline std::vector<std::string> lines(const std::string& s){std::vector<std::string> out;size_t a=0;while(a<s.size()&&out.size()<64){auto b=s.find('\n',a);if(b==std::string::npos)b=s.size();if(b>a)out.push_back(s.substr(a,b-a));a=b+1;}return out;}
inline std::string join(const std::vector<std::string>& v){std::string s;for(auto& x:v)s+=x+"\n";return s;}
// Bounded title extraction; XML is data only. No DTD/entity expansion.
inline std::vector<std::string> feedTitles(const std::string& xml){
 std::vector<std::string> result;if(xml.size()>65536||xml.find("<!DOCTYPE")!=std::string::npos)return result;
 size_t pos=0;while(result.size()<40){auto a=xml.find("<title",pos);if(a==std::string::npos)break;auto b=xml.find('>',a+6);if(b==std::string::npos)break;auto c=xml.find("</title>",b+1);if(c==std::string::npos)break;auto title=xml.substr(b+1,std::min<size_t>(c-b-1,240));pos=c+8;
 if(title.rfind("<![CDATA[",0)==0&&title.size()>=12&&title.substr(title.size()-3)=="]]>")title=title.substr(9,title.size()-12);
 std::string cleaned;bool tag=false;for(char x:title){if(x=='<')tag=true;else if(x=='>')tag=false;else if(!tag)cleaned+=x;}if(!cleaned.empty())result.push_back(cleaned);
 }return result;
}
// Netpbm P4, with whitespace and comments in header. Exactly one binary
// image; reject excess dimensions and truncated inputs before allocating.
inline bool pbm(const std::string& raw,unsigned& w,unsigned& h,std::vector<uint8_t>& out){
 if(raw.size()<8||raw.compare(0,2,"P4"))return false;size_t p=2;
 auto number=[&](unsigned& n){while(p<raw.size()){if(raw[p]=='#'){while(p<raw.size()&&raw[p]!='\n')++p;}else if(std::isspace((unsigned char)raw[p]))++p;else break;}n=0;size_t begin=p;while(p<raw.size()&&std::isdigit((unsigned char)raw[p])){n=n*10+unsigned(raw[p++]-'0');if(n>1000)return false;}return p>begin;};
 if(!number(w)||!number(h)||!w||!h||w>224||h>240||p>=raw.size()||!std::isspace((unsigned char)raw[p]))return false;
 ++p;size_t n=((w+7)/8)*h;if(raw.size()-p!=n)return false;out.assign(raw.begin()+p,raw.end());return true;
}
inline std::string stripMarkup(const std::string& s){std::string o;bool tag=false;for(char c:s){if(c=='<')tag=true;else if(c=='>'){tag=false;o+=' ';}else if(!tag)o+=c;}return o;}
struct FeedItem{std::string title,summary,link;};
inline std::string xmlField(const std::string& xml,const char* tag,size_t cap){
 auto a=xml.find(std::string("<")+tag);if(a==std::string::npos)return {};
 auto start=xml.find('>',a),end=xml.find(std::string("</")+tag+">",start==std::string::npos?a:start);
 if(start==std::string::npos||end==std::string::npos||end<=start)return {};
 auto v=xml.substr(start+1,std::min(cap,end-start-1));
 if(v.rfind("<![CDATA[",0)==0&&v.size()>=12&&v.substr(v.size()-3)=="]]>")v=v.substr(9,v.size()-12);
 return stripMarkup(v);
}
inline std::vector<FeedItem> feedItems(const std::string& xml){
 std::vector<FeedItem> items;if(xml.size()>65536||xml.find("<!DOCTYPE")!=std::string::npos)return items;
 size_t pos=0;while(items.size()<32){auto a=xml.find("<item",pos),b=xml.find("<entry",pos);
 bool atom=b!=std::string::npos&&(a==std::string::npos||b<a);auto start=atom?b:a;if(start==std::string::npos)break;
 const char* close=atom?"</entry>":"</item>";auto end=xml.find(close,start);if(end==std::string::npos)break;pos=end+std::strlen(close);
 auto item=xml.substr(start,end-start);FeedItem f;f.title=xmlField(item,"title",240);f.summary=xmlField(item,atom?"summary":"description",2048);if(f.summary.empty()&&atom)f.summary=xmlField(item,"content",2048);f.link=xmlField(item,"link",512);
 if(atom&&f.link.empty()){auto l=item.find("<link ");if(l!=std::string::npos){auto r=item.find('>',l);auto h=item.find("href=",l);if(h!=std::string::npos&&h<r&&h+5<item.size()){char q=item[h+5];if(q=='"'||q=='\''){auto z=item.find(q,h+6);if(z!=std::string::npos&&z<r)f.link=item.substr(h+6,std::min<size_t>(z-h-6,512));}}}}
 if(!f.title.empty())items.push_back(std::move(f));
 }return items;
}
}
