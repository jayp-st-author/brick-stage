#include "awards.h"
#include "menu.h"
#include "host.h"
#include <memory>

namespace menu {
void awardsPage() {
    Page page{"ADDED SONG AWARDS"};
    unsigned earned=0,total=0;
    for(const auto& a:awards::list()) {
        if(a.available)total+=a.points;
        if(a.unlocked)earned+=a.points;
        auto status=a.unlocked?"Earned":a.available?a.progress:"N/A";
        auto help=a.description+" "+std::to_string(a.points)+" points.";
        if(!a.available)help+=" Source not installed.";
        page.rows.push_back({a.title,help,{},[status]{return status;}});
    }
    page.rows.insert(page.rows.begin(),{"My points","Only added songs count. Unavailable awards are excluded.",
        {},[=]{return std::to_string(earned)+"/"+std::to_string(total);}});
    push(std::move(page));
}

void retroPage() {
    Page page{"RETROACHIEVEMENTS","Casual mode. Original songs only."};
    retro::populate(page);
    if(awards::paused())page.rows.insert(page.rows.begin(),{"Paused","This save is not the one Brick Stage last wrote.",[]{
        auto answer=[](bool keep) {
            awards::resume(keep);
            back();
            back();
            retroPage();
        };
        push({"RETROACHIEVEMENTS","Did this save's Tour include gigs with extra songs?",{
            {"Yes","",[answer]{answer(true);}},
            {"No","",[answer]{answer(false);}},
            {"Not sure","",back}
        }});
    }});
    page.rows.push_back({"Enable","Restart to apply this setting.",
        []{host::set("retro",!host::get("retro",1));},[]{return host::get("retro",1)?"ON":"OFF";}});
    page.rows.push_back({"Restart","Restart Brick Stage.",[]{confirm("Restart now?",host::restart);}});
    push(std::move(page));
}
}

// The address keyboard has only capitals and echoes input. Use a masked menu
// keyboard for passwords, with all printable ASCII and no platform text history.
void retro::credentials(std::function<void(const std::string&,const std::string&)> done) {
    struct Login {
        std::string name,value;
        int pos=0;
        ~Login(){std::fill(value.begin(),value.end(),0);}
    };
    auto edit=std::make_shared<Login>();
    edit->value.reserve(128);
    menu::Page page{"SIGN IN","X deletes. Start accepts. B cancels."};
    page.draw=[edit](video::Picture& top,video::Picture& bottom) {
        auto value=edit->name.empty()?edit->value:std::string(edit->value.size(),'*');
        menu::text(top,28,48,202,(edit->name.empty()?"User  ":"Password  ")+value);
        menu::text(top,28,130,202,"Key  "+(edit->pos==0?std::string("Space"):
            edit->pos==95?std::string("OK"):std::string(1,char(32+edit->pos))));
        for(int i=0;i<96;++i) {
            int x=26+i%12*17,y=31+i/12*17+bottom.rows.pad;
            if(i==edit->pos)menu::text(bottom,x-6,y,8,">");
            menu::text(bottom,x,y,18,!i?"_":i==95?"OK":std::string(1,char(32+i)));
        }
    };
    page.input=[edit,done](int pressed,int touch) {
        int x=touch&255,y=touch>>8;
        if((pressed&2) || (y>=169 && x<90)){menu::back();return;}
        int& pos=edit->pos;
        if(pressed&240)pos=(pos+96+((pressed&64)?-12:(pressed&128)?12:(pressed&32)?-1:1))%96;
        if(x>=23 && x<227 && y>=30 && y<166) {
            pos=(y-30)/17*12+(x-23)/17;
            pressed|=1;
        }
        auto& value=edit->value;
        if((pressed&8) || ((pressed&1) && pos==95)) {
            if(value.empty())return;
            if(edit->name.empty()) {
                edit->name=value;
                value.clear();
            } else {
                done(edit->name,value);
                std::fill(value.begin(),value.end(),0);
                menu::back();
                menu::back();
                menu::retroPage();
            }
        } else if((pressed&1024) && !value.empty()) {
            value.back()=0;
            value.pop_back();
        } else if((pressed&1) && value.size()<128)value+=char(32+pos);
    };
    menu::push(std::move(page));
}
