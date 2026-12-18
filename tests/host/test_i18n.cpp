#include "../../src/ui/I18n.h"
#include "../../src/motion/MotionPolicy.h"
#include "check.h"
using namespace bothy;
TEST(catalog_and_locale) {
 CHECK(i18n::count>=900);
 for(size_t n=0;n<i18n::count;++n){
   const auto& e=i18n::catalog[n];
   CHECK(e.en&&e.it&&e.es&&*e.en&&*e.it&&*e.es);
   CHECK(i18n::find(e.en)==&e);
   if(n)CHECK(std::strcmp(i18n::catalog[n-1].en,e.en)<0);
   CHECK(std::string(i18n::tr(e.en,i18n::Language::English))==e.en);
   CHECK(std::string(i18n::tr(e.en,i18n::Language::Italian))==e.it);
   CHECK(std::string(i18n::tr(e.en,i18n::Language::Spanish))==e.es);
 }
 CHECK(i18n::valid(255)==i18n::Language::English);
 CHECK(i18n::valid(3)==i18n::Language::English);
 CHECK(i18n::searchFold("TAMAÑO ÁÉÍÓÚ È Ñ")=="tamano aeiou e n");
 std::tm t{};t.tm_wday=3;t.tm_mon=11;t.tm_mday=16;
 i18n::select(i18n::Language::English);CHECK(std::string(TR("Language"))=="Language");
 CHECK(i18n::date(t,true)=="Wednesday 16 Dec");
 CHECK(motion::message("Name",{}).find("No GPS")!=std::string::npos);
 i18n::select(i18n::Language::Italian);CHECK(std::string(TR("Language"))=="Lingua");
 CHECK(i18n::date(t,true)=="Mercoledì 16 Dic");
 CHECK(motion::message("Name",{}).find("Nessuna posizione")!=std::string::npos);
 i18n::select(i18n::Language::Spanish);CHECK(std::string(TR("Language"))=="Idioma");
 CHECK(i18n::date(t,true)=="Miércoles 16 Dic");
 CHECK(motion::message("Name",{}).find("Sin posicion")!=std::string::npos);
 for(int n=0;n<3;++n) {i18n::select(i18n::valid(n));auto msg=motion::message("Owner",{-90,180,1760000000,true});CHECK(msg.size()<160);CHECK(msg.find("-90.00000 180.00000")!=std::string::npos);CHECK(msg.find("UTC")!=std::string::npos);}
 i18n::select(i18n::Language::English);
}
int main(){return bothy_test::runAll();}
