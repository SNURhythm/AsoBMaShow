#include "library/StorageArchiveList.h"
#include "storage/StorageInventoryTask.h"
#include <algorithm>
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
using namespace storage_management;
using namespace std::chrono_literals;
int main() {
  std::promise<void> finished;
  auto ready=finished.get_future();
  StorageInventoryTask inventory({
    .preflight=[](const auto &,auto,auto)->StoragePreflight { throw std::runtime_error("I/O interrupted"); },
    .wake=[&]{finished.set_value();}
  });
  inventory.StartPreflight({.groups={{"checked","fake"}}});
  if(ready.wait_for(10s)!=std::future_status::ready) return 1;
  auto rows=inventory.TakeMeasurements();
  auto result=inventory.TakeResult();
  std::cout<<"preflight threw, measurement rows="<<rows.size()<<" known size="<<rows.at(0).totalBytes.has_value()
           <<" result="<<bool(result->preflight)<<" complete="<<result->complete<<"\n";
  using Track=music_playlist::MusicTrack;
  std::cout<<"sizeof Track="<<sizeof(Track)<<" Row="<<sizeof(StorageArchiveRow)<<"\n";
  for(int count:{1000,5000,10000}) {
    std::vector<Track> groups(count);
    StorageGroupArchives archives;
    for(int i=0;i<count;i++) {
      auto &t=groups[i];
      t.groupId=std::to_string(i);
      t.title="Synthetic song no. "+std::to_string(i);
      t.representativeChart.Title=t.title;
      t.representativeChart.SHA256=std::string(64,'a');
      t.representativeChart.BmsPath="song/"+t.groupId+"/chart.bms";
      archives[t.groupId]="catalog.zip";
    }
    StorageGroupSelection selection;
    selection.SetGroups(groups);
    GroupedChartListModel model;
    std::vector<double> times;
    std::size_t emitted=0;
    for(int j=0;j<5;++j) {
      selection.Toggle(groups.front());
      auto start=std::chrono::steady_clock::now();
      model.SetGroups(groups);
      auto rendered=MakeStorageArchiveRows(model.Rows(),archives,selection);
      emitted=rendered.size();
      times.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
    }
    std::sort(times.begin(),times.end());
    std::cout<<"groups="<<count<<" emitted="<<emitted<<" model+rows ms="<<times[2]<<"\n";
  }
}
