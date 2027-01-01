#include "kombo/KomboStore.h"
#include "sqlite3.h"
#include <chrono>
#include <iostream>
#include <stdexcept>
using Clock=std::chrono::steady_clock;
double ms(Clock::time_point t){return std::chrono::duration<double,std::milli>(Clock::now()-t).count();}
int main() {
  sqlite3 *db=nullptr;
  if(sqlite3_open(":memory:",&db)!=SQLITE_OK) return 1;
  for (int count : {1,90,180,365,730}) {
    kombo::State state;
    kombo::Config cfg;
    cfg.assignments={{.id="a",.name="A",.levels={{"table","1","Level1"}}}};
    kombo::configure(state,cfg,20000);
    auto start=Clock::now();
    kombo::advance(state,20000+count-1);
    double days=ms(start);
    kombo::save(db,state);
    sqlite3_stmt *q=nullptr;
    if (sqlite3_prepare_v2(db,"SELECT length(body) FROM kombo_state",-1,&q,nullptr)!=SQLITE_OK ||
        sqlite3_step(q)!=SQLITE_ROW) return 2;
    int bytes=sqlite3_column_int(q,0);
    sqlite3_finalize(q);
    start=Clock::now();
    for(int i=0;i<3;++i) {
      auto loaded=kombo::load(db);
      kombo::record(loaded,{.day=20000+count-1,.chart=std::to_string(i)},0);
      kombo::save(db,loaded);
    }
    std::cout<<"kombo days="<<count<<" advance_ms="<<days<<" bytes="<<bytes<<" mean_load_record_save_ms="<<ms(start)/3<<std::endl;
  }
  for(auto version:{"7","6.5","4294967302"}) {
    auto query=std::string("UPDATE kombo_state SET body=json_set(body,'$.version',")+version+")";
    if(sqlite3_exec(db,query.c_str(),nullptr,nullptr,nullptr)!=SQLITE_OK) return 3;
    try {
      auto state=kombo::load(db);
      std::cout<<"version "<<version<<" accepted as "<<state.version<<"\n";
    } catch(const std::exception &e){std::cout<<"version "<<version<<" refused\n";}
  }
  sqlite3_close(db);
}
