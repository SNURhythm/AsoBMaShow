# 합성 실험의 관찰 출력

[검토 개요](../README.md) · [실행 안내](README.md) · [항목 색인](../INDEX.md)

검토 기준 버전에서 별도로 실행한 프로그램 132개의 출력 발췌다. 이름으로 찾으면 실험 코드와 해당 코드를 직접 인용한 항목으로 이동할 수 있다. 여러 항목의 공통 실험을 문서 앞에서만 언급한 경우에는 분야별 보고서에서 대조한다.

빌드·링크 메시지, 시간과 프로세스 번호가 앞에 붙는 시스템 로그, 반복되는 임시 DB 경로와 코덱 로그는 뺐다. 일부 임시 경로와 주소는 공통 표기로 바꿨다. 잘못된 UTF-8 바이트는 이스케이프해 보존했다. 프로그램별로 마지막에 완료된 실행을 사용했으므로 경과 시간과 생성된 임시 이름 등은 본문의 다른 실행과 다를 수 있다. 종료 코드가 0인 경우에도 출력한 상태가 기대와 다른지 본문에서 확인해야 한다.

## arch_cache

[arch_cache.cpp](arch_cache.cpp) · [A20](../archive.md#a20) · [A21](../archive.md#a21)

```text
owner_cancel=0 owner_success=1 waiter_success=1 waiter_failed_to_index=0 retry=1
owner_cancel=1 owner_success=0 waiter_success=0 waiter_failed_to_index=1 retry=1
other_files=1000 list_cpu_ms=2.327 read_cpu_ms=2.392 list_restores=0 read_restores=1 warm_list_cpu_ms=0.098
other_files=4000 list_cpu_ms=8.785 read_cpu_ms=9.154 list_restores=0 read_restores=1 warm_list_cpu_ms=0.29
other_files=16000 list_cpu_ms=33.776 read_cpu_ms=35.841 list_restores=0 read_restores=1 warm_list_cpu_ms=1.076
```

## arch_journal

[arch_journal.cpp](arch_journal.cpp) · [A22](../archive.md#a22)

```text
zip init_commits=13 through_ready=19 total_commits=29 durable_batches=3
tar init_commits=13 through_ready=19 total_commits=29 durable_batches=3
```

## arch_lookup

[arch_lookup.cpp](arch_lookup.cpp) · [A05](../archive.md#a05) · [A06](../archive.md#a06) · [A07](../archive.md#a07) · [A08](../archive.md#a08)

```text
entries=1000 restore_ms=2.23258 returned=1 pause_calls=0 disk_loads=1
resolve_ms=0.014375 root_ms=0.325042 root_bytes=79750 null_ms=0.323333 song_ms=0.100167 song_bytes=7777
cover.png read=1 bytes=RIFF
entries=4000 restore_ms=8.72983 returned=1 pause_calls=0 disk_loads=1
resolve_ms=0.01375 root_ms=1.22096 root_bytes=337750 null_ms=1.21033 song_ms=0.356458 song_bytes=7777
cover.png read=1 bytes=RIFF
entries=16000 restore_ms=34.3779 returned=1 pause_calls=0 disk_loads=1
resolve_ms=0.013334 root_ms=5.11442 root_bytes=1405751 null_ms=5.15067 song_ms=1.33404 song_bytes=7778
cover.png read=1 bytes=RIFF
readers=4 disk_loads=4 shared=1
readers=4 disk_loads=0 shared=1
fresh returned=0 pause_calls=1
```

## arch_media

[arch_media.cpp](arch_media.cpp) · [A09](../archive.md#a09) · [A10](../archive.md#a10)

```text
extra_names=0 resolve_ms=0.016084 load_visuals_ms=0.1295
artwork=base.bmp bytes=102 cached_ms=0.126416 unchanged=1
artwork=cover.bmp bytes=3145782 cached_ms=10.2097 unchanged=1
extra_names=1000 resolve_ms=0.014291 load_visuals_ms=0.418709
extra_names=4000 resolve_ms=0.014208 load_visuals_ms=1.84854
extra_names=16000 resolve_ms=0.013084 load_visuals_ms=6.79121
```

## arch_publish

[arch_publish.cpp](arch_publish.cpp) · [A15](../archive.md#a15)

```text
published=200 completion=200 duplicates=200
```

## arch_scale

[arch_scale.cpp](arch_scale.cpp) · [A11](../archive.md#a11) · [A12](../archive.md#a12) · [A13](../archive.md#a13)

```text
groups=50 roots=1 cpu_ms=3.093 cancelled_cpu_ms=1.592
groups=50 roots=20 cpu_ms=13.744 cancelled_cpu_ms=11.538
groups=50 roots=100 cpu_ms=56.745 cancelled_cpu_ms=53.413
absent measured=0 reviewed=1 reason_none=1
groups=200 roots=1 cpu_ms=8.061 cancelled_cpu_ms=4.912
groups=200 roots=20 cpu_ms=48.44 cancelled_cpu_ms=45.129
groups=200 roots=100 cpu_ms=217.279 cancelled_cpu_ms=211.8
absent measured=0 reviewed=1 reason_none=1
deleted=10 enumerations=30 entries=185 charts=50
deleted=50 enumerations=150 entries=3925 charts=250
deleted=100 enumerations=300 entries=15350 charts=500
```

## arch_skin

[arch_skin.cpp](arch_skin.cpp) · [A16](../archive.md#a16) · [A17](../archive.md#a17)

```text
pass=1 cache=0 limit=2147483647 batch=3 read=4 success=2 misses=2 images=2 shared_pixels=0
pass=2 cache=1 limit=2147483647 batch=3 read=4 success=2 misses=2 images=2 shared_pixels=1
```

## arch_storage

[arch_storage.cpp](arch_storage.cpp) · [A01](../archive.md#a01) · [A02](../archive.md#a02) · [A03](../archive.md#a03) · [A04](../archive.md#a04)

```text
zip folderVirtual=0 chartVirtual=1 local=1 eligible=0 reason=Not a directory
zip folderVirtual=0 chartVirtual=1 local=0 eligible=1 reason=
tar folderVirtual=0 chartVirtual=1 local=1 eligible=0 reason=Not a directory
tar folderVirtual=0 chartVirtual=1 local=0 eligible=1 reason=
edit=none MiB=1 deleted=1 skipped=0 failed=0 exists=0 checkpoints=109 ms=7.53308
edit=none MiB=16 deleted=1 skipped=0 failed=0 exists=0 checkpoints=1069 ms=59.9842
edit=none MiB=64 deleted=1 skipped=0 failed=0 exists=0 checkpoints=4141 ms=228.784
same_identity=1 ctime_changed=1 edit=chart MiB=1 deleted=0 skipped=1 failed=0 exists=1 checkpoints=14 ms=0.815834
same_identity=1 ctime_changed=1 edit=media MiB=1 deleted=1 skipped=0 failed=0 exists=0 checkpoints=109 ms=7.84417
same_identity=0 ctime_changed=1 edit=mtime MiB=1 deleted=0 skipped=1 failed=0 exists=1 checkpoints=14 ms=0.9375
zip folder=1 measured=9 reviewed=22 eligible=1 deleted=1 failed=0 retained="other/chart.bms" "song.mp4/chart.bms"
zip folder=0 measured=absent reviewed=13 eligible=1 deleted=1 failed=0 retained="other/chart.bms"
tar folder=1 measured=9 reviewed=22 eligible=1 deleted=1 failed=0 retained="other/chart.bms" "song.mp4/chart.bms"
tar folder=0 measured=absent reviewed=13 eligible=1 deleted=1 failed=0 retained="other/chart.bms"
```

## arch_totals

[arch_totals.cpp](arch_totals.cpp) · [A18](../archive.md#a18) · [A19](../archive.md#a19)

```text
zip local=0 archive_shrink=131 parent_before=293 cached=unknown measured=162 refresh=0 child_cached=9 child_measured=9
zip local=1 archive_shrink=131 parent_before=298 cached=293 measured=162 refresh=0 child_cached=9 child_measured=9
tar local=0 archive_shrink=1536 parent_before=3593 cached=unknown measured=2057 refresh=0 child_cached=9 child_measured=9
tar local=1 archive_shrink=1536 parent_before=3598 cached=3593 measured=2057 refresh=0 child_cached=9 child_measured=9
extra_names=0 candidate=1 archive_callbacks=6 unrelated=0
extra_names=100 candidate=1 archive_callbacks=106 unrelated=100
extra_names=1000 candidate=1 archive_callbacks=1006 unrelated=1000
```

## atlas_resources

[atlas_resources.cpp](atlas_resources.cpp) · [F22](../graphics.md#f22) · [F23](../graphics.md#f23) · [F24](../graphics.md#f24) · [F25](../graphics.md#f25)

```text
SDL width=22
SDL width=45
outline=0 visible=368 black=0 advance=22+0 kerning=0
outline=67 visible=528 black=4 advance=22+0 kerning=0
outline=102 visible=528 black=4 advance=22+0 kerning=0
outline=120 visible=528 black=4 advance=22+0 kerning=0
outline=128 visible=528 black=0 advance=22+0 kerning=0
outline=137 visible=528 black=54 advance=22+0 kerning=0
outline=254 visible=528 black=54 advance=22+0 kerning=0
outline=255 visible=528 black=0 advance=22+0 kerning=0
outline=0 neighbor 0 0 0 0 center 255 255 255 128
outline=255 neighbor 255 255 255 128 center 0 0 0 191
columns=24 rows=1 allocations=4 bytes=2304 retained=768
columns=24 rows=32 allocations=4 bytes=73728 retained=24576
columns=24 rows=128 allocations=4 bytes=294912 retained=98304
columns=26 rows=1 allocations=4 bytes=2496 retained=832
columns=26 rows=32 allocations=4 bytes=79872 retained=26624
columns=26 rows=128 allocations=4 bytes=319488 retained=106496
simple.chp bytes=2097152 images=2 unused=1 created=2
full.chp bytes=8388608 images=8 unused=7 created=8
```

## av_codecs

[av_codecs.cpp](av_codecs.cpp) · [D35](../audiovisual.md#d35)

```text
n=20000 perFile=1 accepted=20000 cpuMs=277.506
n=20000 perFile=0 accepted=20000 cpuMs=0.278
n=20000 perFile=0 accepted=20000 cpuMs=0.281
n=20000 perFile=1 accepted=20000 cpuMs=270.034
```

## av_decoder

[av_decoder.cpp](av_decoder.cpp) · [D37](../audiovisual.md#d37) · [D38](../audiovisual.md#d38)

```text
frames=0 accepted=1 first=0
frames=64 accepted=1 first=14398
invalid accepted=0 openFailures=3
```

## av_music

[av_music.cpp](av_music.cpp) · [D26](../audiovisual.md#d26) · [D27](../audiovisual.md#d27) · [D28](../audiovisual.md#d28) · [D31](../audiovisual.md#d31) · [D32](../audiovisual.md#d32)

```text
runs=32 video2=32 different=18
created playlist id=1 error=
visible=02143 saved=01234 savedAfterSelect=02143
save input=3 playlistRows=2 error=[]
append duplicate playlistRows=2 queueRows=3
```

## av_preview

[av_preview.cpp](av_preview.cpp) · [D16](../audiovisual.md#d16)

```text
master=0 explicit=0 output=14399,14399
master=0 explicit=1 output=0,0
```

## av_queue

[av_queue.cpp](av_queue.cpp) · [D01](../audiovisual.md#d01) · [D02](../audiovisual.md#d02) · [D03](../audiovisual.md#d03)

```text
before previous=Track 2 next=none after previous=Track 1 next=Track 1
append n=10 inserts=55 us=2295
append n=100 inserts=5050 us=87845
append n=300 inserts=45150 us=650942
SQL error while saving now playing track: synthetic
append=1 error=[] memory=3 db=2
```

## av_video

[av_video.cpp](av_video.cpp) · [D07](../audiovisual.md#d07) · [D08](../audiovisual.md#d08) · [D09](../audiovisual.md#d09) · [D34](../audiovisual.md#d34)

```text
verified <work>/timestamp-coded.mkv: 20 frames, 16x16, 1000 ms, 3102 bytes
miss ready=0 pending=100 decoded=3 uploads=0
forward step=1 us=150000
forward step=2 us=300000
forward step=3 us=450000
forward step=4 us=600000
forward step=5 us=750000
forward step=6 us=900000
forward seek count incl. startup=1
before disable active=1
after enable active=0
after rewind active=1
coded=160x120 SAR=4/3 rotation=-90 BGA=160x120
```

## calendar

[calendar.cpp](calendar.cpp) · [R26](../records.md#r26)

```text
rollback=0 earned=10 local=2026-05-31 points=10 displayed=2026-05-31 points=10 week=10 month=10
adjusted
rollback=1 earned=10 local=2026-05-31 points=10 displayed=2026-06-01 points=0 week=0 month=0
adjust failed: Only today's assignments can be adjusted.
```

## cat_costs

[cat_costs.cpp](cat_costs.cpp) · [C16](../catalog.md#c16) · [C17](../catalog.md#c17) · [C18](../catalog.md#c18) · [C19](../catalog.md#c19)

```text
n=1000
count-favorite result=1 vm=46073 statements=1 rich=0 folder=0 minmax=0 ms=1.51567
rank-favorite result=-1 vm=125 statements=1 rich=0 folder=0 minmax=0 ms=0.278
sync-one result=1 vm=5026 statements=2 rich=0 folder=1000 minmax=0 ms=2.32004
duration-resolve result=1000 vm=81904 statements=6 rich=0 folder=0 minmax=1 ms=3.11279
duration-page-1 result=128 vm=219322 statements=4 rich=128 folder=0 minmax=1 ms=9.87996
duration-page-2 result=128 vm=219194 statements=4 rich=128 folder=0 minmax=1 ms=9.94479
score-page result=128 vm=166241 statements=3 rich=128 folder=0 minmax=0 ms=7.63642
remove-one result=1 vm=49345 statements=29 rich=1001 folder=0 minmax=0 ms=4.20396
folders remaining=1001
n=10000
count-favorite result=1 vm=460073 statements=1 rich=0 folder=0 minmax=0 ms=11.7124
rank-favorite result=-1 vm=125 statements=1 rich=0 folder=0 minmax=0 ms=0.29675
sync-one result=1 vm=50026 statements=2 rich=0 folder=10000 minmax=0 ms=29.7127
duration-resolve result=10000 vm=808365 statements=6 rich=0 folder=0 minmax=1 ms=26.6945
duration-page-1 result=128 vm=2136322 statements=4 rich=128 folder=0 minmax=1 ms=89.6778
duration-page-2 result=128 vm=2136194 statements=4 rich=128 folder=0 minmax=1 ms=91.6949
score-page result=128 vm=1606241 statements=3 rich=128 folder=0 minmax=0 ms=66.9551
remove-one result=1 vm=490345 statements=29 rich=10001 folder=0 minmax=0 ms=38.1412
folders remaining=10001
n=50000
count-favorite result=1 vm=2300073 statements=1 rich=0 folder=0 minmax=0 ms=56.4054
rank-favorite result=-1 vm=125 statements=1 rich=0 folder=0 minmax=0 ms=0.272375
sync-one result=1 vm=250026 statements=2 rich=0 folder=50000 minmax=0 ms=173.106
duration-resolve result=50000 vm=4040865 statements=6 rich=0 folder=0 minmax=1 ms=136.32
duration-page-1 result=128 vm=10656322 statements=4 rich=128 folder=0 minmax=1 ms=460.088
duration-page-2 result=128 vm=10656194 statements=4 rich=128 folder=0 minmax=1 ms=476.747
score-page result=128 vm=8006241 statements=3 rich=128 folder=0 minmax=0 ms=340.851
remove-one result=1 vm=2450345 statements=29 rich=50001 folder=0 minmax=0 ms=190.595
folders remaining=50001
```

## cat_courses

[cat_courses.cpp](cat_courses.cpp) · [C33](../catalog.md#c33) · [C34](../catalog.md#c34) · [C35](../catalog.md#c35)

```text
level=[] title=[]
Missing digest stages=2 exists=1 courseKeyEmpty=0
Uninstalled stages=3 exists=0 courseKeyEmpty=0
group=[Course] title=[Course *1] session=[Course Course *1]
```

## cat_folders

[cat_folders.cpp](cat_folders.cpp) · [C31](../catalog.md#c31) · [C32](../catalog.md#c32)

```text
n=1000 pass=1 folderRows=1000 rawRows=1000 metadata=1000 menu=5 vm=14078
n=1000 pass=2 folderRows=1000 rawRows=1000 metadata=1000 menu=5 vm=14078
after refresh deleted=1000 charts=0 staleFolders=1000 entries=1
n=10000 pass=1 folderRows=10000 rawRows=10000 metadata=10000 menu=5 vm=140078
n=10000 pass=2 folderRows=10000 rawRows=10000 metadata=10000 menu=5 vm=140078
after refresh deleted=10000 charts=0 staleFolders=10000 entries=1
n=50000 pass=1 folderRows=50000 rawRows=50000 metadata=50000 menu=5 vm=700078
n=50000 pass=2 folderRows=50000 rawRows=50000 metadata=50000 menu=5 vm=700078
after refresh deleted=50000 charts=0 staleFolders=50000 entries=1
```

## cat_identity

[cat_identity.cpp](cat_identity.cpp) · [C01](../catalog.md#c01) · [C02](../catalog.md#c02) · [C03](../catalog.md#c03) · [C13](../catalog.md#c13) · [C14](../catalog.md#c14) · [C15](../catalog.md#c15)

```text
one favorite: PLAY=2 MUSIC=1
favorite A_B review=2
favorite AxB review=0
after removing B: A_B favorite=0 review=2
after removing B: AxB favorite=0 review=0
A_B matches 2
physical selector=1 selectedCopy=1 song favorite targets=0 raw=1
table title=AxB table sha=a file sha=b raw title=A_B SHA index=-1
all badge=3 rows=2 no play=2
CLEAR rank=100
CLEAR rank=50
child registration=1 removed=3 remaining=0
```

## cat_removal

[cat_removal.cpp](cat_removal.cpp) · [C21](../catalog.md#c21) · [C22](../catalog.md#c22) · [C23](../catalog.md#c23) · [C24](../catalog.md#c24)

```text
mode=1 before revision=3 reader=1
SQL error while getting all charts: access to chart_meta.artist is prohibited
mode=1 result=1 removed=0 entries=0 after revision=4 reader=1 caches=0
mode=2 before revision=6 reader=1
SQL error while clearing folders: not authorized
mode=2 result=0 removed=-1 entries=1 after revision=6 reader=0 caches=0
mode=3 before revision=8 reader=1
SQL error while preparing archive scan cache delete: not authorized
mode=3 result=1 removed=1 entries=0 after revision=10 reader=0 caches=1
mode=4 before revision=12 reader=1
mode=4 result=1 removed=2 entries=0 after revision=14 reader=0 caches=0
mode=5 before revision=16 reader=1
inside commit revision=18 reader=1
mode=5 result=1 removed=1 entries=0 after revision=18 reader=0 caches=0
```

## cat_scan

[cat_scan.cpp](cat_scan.cpp) · [C04](../catalog.md#c04) · [C05](../catalog.md#c05) · [C06](../catalog.md#c06) · [C07](../catalog.md#c07)

```text
initial completed=1 committed=1 changes=1 count=1 title=Initial hash=c18ad28f preview="" readme=0
refresh completed=1 committed=1 changes=1 count=1 title=Initial hash=c18ad28f preview="" readme=1
scoped completed=1 committed=1 changes=1 count=1 title=Replacement with more characters hash=39d117cf preview="preview.ogg" readme=1
scoped invalid completed=1 committed=1 changes=0 count=1 title=Replacement with more characters hash=39d117cf preview="preview.ogg" readme=1
new folder completed=1 committed=1 changes=2 count=1
both completed=1 committed=1 changes=1 count=2 title=Valid again hash=9dd2748d preview="preview.ogg" readme=1
rebuild completed=0 committed=0 changes=0 count=0
```

## cat_source

[cat_source.cpp](cat_source.cpp) · [C28](../catalog.md#c28) · [C29](../catalog.md#c29) · [C30](../catalog.md#c30)

```text
local source=1 local update=0 error=Difficulty table does not have an updateable source URL
after deletion=0
after rescan=1
list=["header.json"] ok=0 tables=0 error=Could not find a bmstable header link in the table webpage
list=[{"name":"Demo","url":"header.json"}] ok=1 tables=1 error=Imported 1, skipped 0 of 1 tables.
list=["/demo/header.json"] ok=1 tables=1 error=Imported 1, skipped 0 of 1 tables.
mixed stages=2
```

## cat_table_costs

[cat_table_costs.cpp](cat_table_costs.cpp) · [C25](../catalog.md#c25) · [C26](../catalog.md#c26) · [C27](../catalog.md#c27)

```text
courses=1 pass=1 imported=1 changed=1003 revisionDelta=1 prepareInserts=1000
courses=1 pass=2 imported=1 changed=2005 revisionDelta=1 prepareInserts=1000
loaded=1 readQueries=5
courses=10 pass=1 imported=1 changed=1021 revisionDelta=1 prepareInserts=1000
courses=10 pass=2 imported=1 changed=2041 revisionDelta=1 prepareInserts=1000
loaded=10 readQueries=14
courses=100 pass=1 imported=1 changed=1201 revisionDelta=1 prepareInserts=1000
courses=100 pass=2 imported=1 changed=2401 revisionDelta=1 prepareInserts=1000
loaded=100 readQueries=104
```

## cat_tables

[cat_tables.cpp](cat_tables.cpp) · [C08](../catalog.md#c08) · [C09](../catalog.md#c09) · [C10](../catalog.md#c10) · [C11](../catalog.md#c11)

```text
level:1: size=1 counts=0
level:1:1 size=1 counts=1
empty key count=1
group=[] courses=2 stages=3
group=[Named] courses=1 stages=1
list success=1 message=Imported 0, skipped 1 of 2 tables. Failed 1.
list success=1 message=Imported 0, skipped 1 of 1 tables.
data=[{] success=0 remaining=2
data=[{"error":"backend unavailable"}] success=1 remaining=0
data=[null] success=1 remaining=0
data=[] success=1 remaining=0
data=[[{"title":"missing"}]] success=1 remaining=0
```

## compat_bridge

[compat_bridge.cpp](compat_bridge.cpp) · [W01](../skin-formats.md#w01) · [W02](../skin-formats.md#w02) · [W03](../skin-formats.md#w03) · [W07](../skin-formats.md#w07) · [W10](../skin-formats.md#w10) · [W11](../skin-formats.md#w11)

```text
menu skin=0 time=180000000 play_ms=-1 press_ms=-1 menu_ms=180000
menu skin=250000 time=180000000 play_ms=-1 press_ms=-1 menu_ms=180000
menu skin=2000000 time=180000000 play_ms=-1 press_ms=-1 menu_ms=180000
play skin=1000000 start=-3000000 press=500000 time=8000000 play_ms=11000 press_ms=7500 menu_ms=8000
gauge=29.99 band=232
gauge=30 band=232
gauge=30.01 band=233
gauge=59.99 band=235
gauge=60 band=235
gauge=60.01 band=236
gauge=100 band=240
notes=1000 hits=0 median_us=0.44084
notes=1000 hits=2100 median_us=0.00417
notes=5000 hits=0 median_us=2.22958
notes=5000 hits=2100 median_us=0.00417
notes=20000 hits=0 median_us=8.90875
notes=20000 hits=2100 median_us=0.00417
autoPlayMarkVisible=0 autoplay_off=1 autoplay_on=0 named_on=0
autoPlayMarkVisible=1 autoplay_off=1 autoplay_on=0 named_on=0
selector=2241 count=1 flag=0 supported=1 inverse=1
selector=2242 count=1 flag=0 supported=1 inverse=1
selector=2243 count=1 flag=1 supported=1 inverse=0
selector=2244 count=1 flag=1 supported=1 inverse=0
selector=2245 count=1 flag=1 supported=1 inverse=0
selector=2246 count=1 flag=0 supported=1 inverse=1
table_song=0 named=0 name= level= full=
table_song=0 named=0 name=FixtureTable level=Lv7 full=Lv7FixtureTable
```

## compat_choices

[compat_choices.cpp](compat_choices.cpp) · [W04](../skin-formats.md#w04) · [W05](../skin-formats.md#w05) · [W06](../skin-formats.md#w06)

```text
theme.lr2skin random=-1 choices=bg-blue.bmp,bg-red.bmp,Random, selectable=1 saved=-1 runtime=920 scene=1000 saved=921 runtime=921 scene=2000 unpinned_first=8/8
theme.json random=-1 choices= selectable=1 saved=-1 runtime=920 scene=1000 saved=921 runtime=921 scene=1000 unpinned_first=8/8
theme.luaskin random=-1 choices=bg-blue.bmp,bg-red.bmp,Random, selectable=1 saved=-1 runtime=921 scene=1000 path=skin/SyntheticChoices/art/bg-red.bmp bytes=58 saved=921 runtime=921 scene=1000 unpinned_first=5/8
prefix.luaskin random=-1 choices=bg-blue.bmp,bg-red.bmp,Random, selectable=1 saved=-1 runtime=921 scene=1000 path=skin/SyntheticChoices/art/bg-bg-red.bmp bytes=0 saved=921 runtime=921 scene=1000 unpinned_first=7/8
```

## compat_scaling

[compat_scaling.cpp](compat_scaling.cpp) · [W08](../skin-formats.md#w08) · [W09](../skin-formats.md#w09)

```text
LR2 keys=120 ms=0.052833
LR2 keys=480 ms=0.572083
LR2 keys=960 ms=3.24833
LR2 keys=1920 ms=15.9962
Lua pairs=120 ms=0.390625
Lua pairs=480 ms=1.78904
Lua pairs=960 ms=4.06367
Lua pairs=1920 ms=10.5355
```

## dev_bindings

[dev_bindings.cpp](dev_bindings.cpp) · [B01](../devices.md#b01) · [B02](../devices.md#b02) · [B03](../devices.md#b03) · [B14](../devices.md#b14)

```text
2P mode=7 bindable=1 saved=1 press lanes=
2P mode=14 bindable=1 saved=1 press lanes=8,
inverted + then - conflicts=0 saved=2 press lanes=0,1,
unused + conflicts=1 saved=2 press lanes=
midi requested=0.11 activation=0.11 release=0.1 releaseEditable=0 error= velocity=15 saved=1 press lanes=0,
midi requested=0.05 activation=0.2 release=0.1 releaseEditable=0 error= velocity=15 saved=1 press lanes=
same scene back=1 confirm=0
new scene back=0 confirm=1
```

## dev_nav

[dev_nav.cpp](dev_nav.cpp) · [B12](../devices.md#b12) · [B13](../devices.md#b13)

```text
unmapped back=1 confirm=0 none=0 rows=0 shortcuts=0
pause back=0 confirm=0 none=1 rows=0 shortcuts=0
lane1 back=1 confirm=0 none=0 rows=0 shortcuts=1
start back=0 confirm=1 none=0 rows=0 shortcuts=1
release back=0 confirm=0 none=1 rows=0 shortcuts=1
start+scratch back=0 confirm=0 none=1 rows=0 shortcuts=0
release back=0 confirm=0 none=1 rows=-89 shortcuts=0
```

## dev_pause

[dev_pause.cpp](dev_pause.cpp) · [B04](../devices.md#b04) · [B05](../devices.md#b05)

```text
pause=0 speed delta=0 exit=0 cover delta=0
pause=1 speed delta=-1 exit=1 cover delta=11
```

## dev_touch

[dev_touch.cpp](dev_touch.cpp) · [B06](../devices.md#b06) · [B07](../devices.md#b07) · [B08](../devices.md#b08) · [B09](../devices.md#b09)

```text
collision slide=0 recover=0 +0@10 +1@20
collision slide=1 recover=1 +0@10 +1@20 +2@30 -2@40 -0@50 -1@50
flick drag=0 dy sign=-1 +7@20 -7@60
flick drag=0 dy sign=1 +7@20 -7@60
flick drag=1 dy sign=-1 +7@20 -7@30 +7@40 -7@50
flick drag=1 dy sign=1 +7@20 -7@60
spin width=900 from=0 measured=3.99999 ticks=1 +7@20
spin width=900 from=90 measured=4 ticks=1 +7@20
spin width=1600 from=0 measured=7.08631 ticks=2 +7@20
spin width=1600 from=90 measured=2.25251 ticks=0
return other=0 accepted=1 +-1@10 --1@20
return other=1 accepted=1 +-1@10 --1@20 +-1@30
```

## fmt_meter

[fmt_meter.cpp](fmt_meter.cpp) · [P16](../formats.md#p16) · [P17](../formats.md#p17) · [P18](../formats.md#p18) · [P22](../formats.md#p22) · [P23](../formats.md#p23) · [P24](../formats.md#p24)

```text
demo.bms notes=10 count=3 beat=120 lead=1500000 scales=0.75,0.75,0.75,0.75,
demo.bmson notes=10 count=4 beat=120 lead=2000000 scales=0.75,0.75,0.75,0.75,
modified=1 branch=1 lanes=8 order=ASSIGN:S1234567 valid=1  fixed=1 notes=2 viewerNotes=2 launchNotes=2
modified=0 branch=2 lanes=6 order=ASSIGN:S1234567 valid=0 Expected 6 lane symbols. fixed=2 notes=3 viewerNotes=3 launchNotes=3
modified=0 branch=3 lanes=6 order=ASSIGN:S1234567 valid=0 Expected 6 lane symbols. fixed=0 notes=2 viewerNotes=3 launchNotes=2
in=12 out=12
in=2 out=21
in=22 out=22
dp=1 p2=MIRROR lanes=6,8,
dp=1 p2=NORMAL lanes=6,14,
dp=0 p2=MIRROR lanes=6,0,
dp=0 p2=NORMAL lanes=6,0,
useReplayMode=0 notes=2
useReplayMode=1 notes=3
```

## fmt_source

[fmt_source.cpp](fmt_source.cpp) · [P01](../formats.md#p01) · [P02](../formats.md#p02) · [P03](../formats.md#p03) · [P04](../formats.md#p04) · [P05](../formats.md#p05) · [P06](../formats.md#p06) · [P07](../formats.md#p07) · [P08](../formats.md#p08) · [P15](../formats.md#p15) · [P26](../formats.md#p26) · [P27](../formats.md#p27)

```text
normal title= decoded=1 bpm=120/120/120 first=120 notes=1 parser=2, drawer=2=2/2, highlight=02, lanes=1, mines=0/0
mac title= decoded=0 bpm=120/120/120 first=120 notes=1 parser=2, drawer= highlight=02, lanes=1, mines=0/0
utf16 title= decoded=0 bpm=120/120/120 first=120 notes=1 parser=2, drawer= highlight=02, lanes=1, mines=0/0
digits title= decoded=1 bpm=120/120/120 first=120 notes=1 parser=2, drawer= highlight=01,02, lanes=1, mines=0/0
nested title= decoded=1 bpm=120/120/120 first=120 notes=2 parser=2,1,3, drawer=2=2/2,11=1/3, highlight=01,03, lanes=0,2, mines=0/0
origin title= decoded=1 bpm=0/0/120 first=120 notes=2 parser= drawer= highlight=78,0102, lanes=0,0, mines=0/0
origin-extended title= decoded=1 bpm=0/0/120 first=120 notes=2 parser= drawer= highlight=01,0102, lanes=0,0, mines=0/0
utf8-bom title= decoded=1 bpm=120/120/120 first=120 notes=2 parser= drawer= highlight=0102, lanes=0,0, mines=0/0
rejected bom-first-bpm
no-bom-first-bpm title=Melody decoded=1 bpm=120/120/120 first=120 notes=2 parser= drawer= highlight=0102, lanes=0,0, mines=0/0
bms title= decoded=1 bpm=120/120/120 first=120 notes=1 parser= drawer= highlight=01,000A, lanes=0, mines=1/1
json-Melody title=Melody decoded=1 bpm=120/120/120 first=120 notes=1 parser= drawer= highlight= lanes=0, mines=0/1
{"version":"1.0.0","info":{"title":"Melody","init_bpm":120},"soun
json-한글 title=한글 decoded=0 bpm=120/120/120 first=120 notes=1 parser= drawer= highlight= lanes=0, mines=0/1
{"version":"1.0.0","info":{"title":"﨑懋ｸ�","init_bpm":120}
json-夜 title=夜 decoded=0 bpm=120/120/120 first=120 notes=1 parser= drawer= highlight= lanes=0, mines=0/1
{"version":"1.0.0","info":{"title":"螟�","init_bpm":120},"soun
json-風 title=風 decoded=0 bpm=120/120/120 first=120 notes=1 parser= drawer= highlight= lanes=0, mines=0/1
{"version":"1.0.0","info":{"title":"鬚ｨ","init_bpm":120},"soun
json-星 title=星 decoded=0 bpm=120/120/120 first=120 notes=1 parser= drawer= highlight= lanes=0, mines=0/1
{"version":"1.0.0","info":{"title":"譏�","init_bpm":120},"soun
json-노래 title=노래 decoded=0 bpm=120/120/120 first=120 notes=1 parser= drawer= highlight= lanes=0, mines=0/1
{"version":"1.0.0","info":{"title":"��ｸ�椈","init_bpm":1
timeline count=992 ms=1.13875 sum=153605
timeline count=2000 ms=4.91342 sum=624688
timeline count=4000 ms=19.3635 sum=2.49938e+06
timeline count=8000 ms=77.3555 sum=9.99875e+06
rest=00 cursor=3000000 start=2999999 cells=00,00, start=3000000 cells=
rest=02 cursor=3000000 start=2999999 cells=02,00, start=3000000 cells=02,00,
bmson notes=1000 bytes=33917 options=0 scan_ms=0.022542
bmson notes=4000 bytes=138250 options=0 scan_ms=0.08925
bmson notes=8000 bytes=278250 options=0 scan_ms=0.178208
bmson notes=16000 bytes=558250 options=0 scan_ms=0.358125
```

## fmt_timing

[fmt_timing.cpp](fmt_timing.cpp) · [P02](../formats.md#p02) · [P09](../formats.md#p09) · [P10](../formats.md#p10) · [P11](../formats.md#p11) · [P12](../formats.md#p12) · [P13](../formats.md#p13) · [P14](../formats.md#p14)

```text
bms notes=3 mines=0 bpm=120/180 speed=4/2.66667 level=3/0
bms-mines notes=3 mines=2 bpm=120/120 speed=4/4 level=3/0
json-mines notes=3 mines=2 bpm=120/180 speed=4/2.66667 level=0/0
origin notes=2 mines=0 bpm=0/120 speed=1/4 level=3/0
level notes=3 mines=0 bpm=120/180 speed=4/2.66667 level=3/12
demo.bms { notes=-1
demo.bms ( notes=3
demo.pms { notes=-1
demo.pms ( notes=3
beat-14k lanes=16 order=L123456789ABCDER valid=1
popn-5k lanes=5 order=12345 valid=1
keyboard-24k lanes=26 order=S123456789ABCDE valid=0 Expected 26 lane symbols.
keyboard-24k-double lanes=52 order=L123456789ABCDER valid=0 Expected 52 lane symbols.
dp lanes=14,6,
dp lanes=0,8,
n=512 distinct=0 ms=0.00775 sum=360
n=512 distinct=1 ms=0.073166 sum=360
n=1024 distinct=0 ms=0.016125 sum=360
n=1024 distinct=1 ms=0.222875 sum=360
n=2048 distinct=0 ms=0.031375 sum=360
n=2048 distinct=1 ms=0.792584 sum=360
n=4096 distinct=0 ms=0.061542 sum=360
n=4096 distinct=1 ms=2.972 sum=360
```

## gfx_costs

[gfx_costs.cpp](gfx_costs.cpp) · [F11](../graphics.md#f11) · [F14](../graphics.md#f14) · [F15](../graphics.md#f15)

```text
integer bindings=0 allocations=0 bytes=0
integer bindings=100 allocations=300 bytes=10400
integer bindings=1000 allocations=3000 bytes=104000
integer bindings=4000 allocations=12000 bytes=416000
frames=1 1000 evaluations us=11.625
frames=16 1000 evaluations us=56.917
frames=64 1000 evaluations us=202.625
frames=256 1000 evaluations us=838.625
frames=1024 1000 evaluations us=3088.83
hits=64 us=16.834 allocations=256
1000 repeats of newest us=588.541
hits=128 us=32.625 allocations=512
1000 repeats of newest us=757.708
hits=256 us=64.083 allocations=1024
1000 repeats of newest us=1455.88
hits=512 us=133.416 allocations=2048
1000 repeats of newest us=2783.88
checksum=95360
```

## gfx_fonts

[gfx_fonts.cpp](gfx_fonts.cpp) · [F02](../graphics.md#f02) · [F03](../graphics.md#f03) · [F04](../graphics.md#f04) · [F05](../graphics.md#f05) · [F06](../graphics.md#f06) · [F17](../graphics.md#f17)

```text
bitmap stop plan=0 cancelled=1 atlases=0
retained=1 after shutdown=0
Images/*.png plan=1 cancelled=0 atlases=0
images=1
Images/*.PNG plan=1 cancelled=0 atlases=0 skin.resource.missing_optional
images=0
Images/A.PNG plan=1 cancelled=0 atlases=0
images=1
decoded bytes=0 retained=1 same ptr=1 after destruction=0
validation=0
decoration first plan=1 cancelled=0 atlases=0 skin.resource.image_decode_failed
images=0
validation=0
notes first plan=0 cancelled=0 atlases=0 skin.resource.image_decode_failed
page.png plan=1 cancelled=0 atlases=1
changed, warm plan=1 cancelled=0 atlases=1
changed, cold plan=0 cancelled=0 atlases=0 skin.resource.image_decode_failed
fixture.ttf plan=1 cancelled=0 atlases=1
changed, warm plan=1 cancelled=0 atlases=1
changed, cold plan=0 cancelled=0 atlases=0 skin.resource.glyph_missing
nine styles, input bytes=148209408
first plan=0 cancelled=0 atlases=0 skin.resource.encoded_limit
second plan=1 cancelled=0 atlases=9
after clear plan=0 cancelled=0 atlases=0 skin.resource.encoded_limit
optional first plan=1 cancelled=0 atlases=8 skin.resource.encoded_limit
optional second plan=1 cancelled=0 atlases=9
```

## gfx_layout

[gfx_layout.cpp](gfx_layout.cpp) · [F07](../graphics.md#f07) · [F08](../graphics.md#f08)

```text
fixed
content=360x58 wrap=0 draw=442x24 x=-41
content=300x58 wrap=0 draw=442x24 x=-71
content=300x58 wrap=300 draw=294x47 x=3
automatic
content=360x47 wrap=360 draw=344x47 x=8
content=300x47 wrap=300 draw=294x47 x=3
content=300x47 wrap=300 draw=294x47 x=3
strike LIGHT ASSIST EASY or above width=80 metrics=80x198 raster/2=79x165
strike 88.00% EX or above width=117 metrics=117x99 raster/2=117x66
```

## gfx_movies

[gfx_movies.cpp](gfx_movies.cpp) · [F09](../graphics.md#f09) · [F10](../graphics.md#f10)

```text
second movie catalog=0 marker remaining=0
none=22 image=18 movie=12 both=12
```

## hidden_controls

[hidden_controls.cpp](hidden_controls.cpp) · [M02](../media.md#m02) · [M05](../media.md#m05) · [M06](../media.md#m06)

```text
clip bottom=205 y=90 clicked=2
clip bottom=205 y=200 clicked=4
clip bottom=205 y=220 clicked=4
clip bottom=205 y=270 clicked=5
clip bottom=205 y=330 clicked=0
pressed 2, clear, reuse, released=102
cancel=0 three new taps after page returns=0
cancel=1 three new taps after page returns=3
```

## history

[history.cpp](history.cpp) · [R05](../records.md#r05) · [R06](../records.md#r06) · [R07](../records.md#r07)

```text
previous before import=150 after=-1 local lamp=300 repository=180
speed 80 lamp=50 recent lamp=0 recent score=0 recap lamp=1
3599.2 second gap, session length in seconds=1
```

## hw_cost

[hw_cost.cpp](hw_cost.cpp) · [X18](../hardware.md#x18) · [X19](../hardware.md#x19) · [X20](../hardware.md#x20)

```text
gyro fresh=1 updates=0 calls=12000 bytes=384000
gyro fresh=0 updates=0 calls=0 bytes=0
notes=1000 reserved_vectors=168168 new_calls=102 new_bytes=213876 ctor_us=39 release_ns=3734
notes=10000 reserved_vectors=1680168 new_calls=123 new_bytes=2070564 ctor_us=377 release_ns=38372
notes=50000 reserved_vectors=8400168 new_calls=137 new_bytes=10118804 ctor_us=2700 release_ns=512307
```

## hw_events

[hw_events.cpp](hw_events.cpp) · [X07](../hardware.md#x07) · [X08](../hardware.md#x08) · [X09](../hardware.md#x09) · [X10](../hardware.md#x10) · [X11](../hardware.md#x11) · [X17](../hardware.md#x17) · [X22](../hardware.md#x22)

```text
threshold before=0.204 after=0.2 saves=2 presses=0/1
MIDI direct=0 pumpBefore=0 order=NDC edges=PR connected=1
gyro extraPump=0 high=0 editable=111 edges=P8R132
MIDI direct=0 pumpBefore=1 order=DCN edges=P connected=1
gyro extraPump=0 high=1 editable=111 edges=P8R132
keyboard regained=0 edges=PR
cancel=0 held=1 pressed=1 edge=1
keyboard byDevice=0 edges=P1000R10000P11000R20000
monitor key=0 before=1 after=builtin:gyroscope-turntable/0
MIDI direct=1 pumpBefore=0 order=DCN edges=P connected=1
gyro extraPump=1 high=0 editable=111 edges=P8R69P72R132
MIDI direct=1 pumpBefore=1 order=DCN edges=P connected=1
gyro extraPump=1 high=1 editable=111 edges=P8R69P72R132
keyboard regained=1 edges=
cancel=1 held=1 pressed=0 edge=0
keyboard byDevice=1 edges=P1000R20000
monitor key=1 before=1 after=keyboard/1
```

## hw_sdl

[hw_sdl.cpp](hw_sdl.cpp) · [X02](../hardware.md#x02) · [X03](../hardware.md#x03) · [X04](../hardware.md#x04) · [X05](../hardware.md#x05) · [X06](../hardware.md#x06) · [X12](../hardware.md#x12) · [X13](../hardware.md#x13)

```text
overlap xinput=0 disconnects=0 map=0 edges=PR survivingInstance=1
overlap xinput=1 disconnects=0 map=0 edges= survivingInstance=1
hat watch=0 reverse=0 scratch=0 edges=PRPR
hat watch=0 reverse=1 scratch=0 edges=PR
hat watch=0 reverse=0 scratch=1 edges=PRPR
hat watch=0 reverse=1 scratch=1 edges=PBPR
hat watch=1 reverse=0 scratch=0 edges=PRPR
hat watch=1 reverse=1 scratch=0 edges=PR
hat watch=1 reverse=0 scratch=1 edges=PRPR
hat watch=1 reverse=1 scratch=1 edges=PBPR
win vk=21 sdl=144 native=0 edges=
win vk=25 sdl=145 native=0 edges=
win vk=179 sdl=271 native=262 edges=
win vk=65 sdl=4 native=4 edges=P
win Y=-32768 normalized=-1 edges=P
win Y=-32767 normalized=-0.999969 edges=
hotplug windows=1 upCount=1 legacy=P0 realtime=
hotplug windows=0 upCount=1 legacy= realtime=PR
pointer mode=0 first=P3P4R4 retap=R3
pointer mode=1 first=P3P4R4 retap=R3
pointer mode=2 first=P3P4R4R3 retap=P3R3
```

## ir_projection

[ir_projection.cpp](ir_projection.cpp) · [I12](../ranking.md#i12) · [I19](../ranking.md#i19)

```text
generation=1700000100000 added=256 removed=0 reapplied=1 rows=256 revision-delta=1
generation=1700000100001 added=0 removed=0 reapplied=1 rows=256 revision-delta=1
generation=1700000100002 added=0 removed=0 reapplied=1 rows=256 revision-delta=1
all=190 lr2-present=0
```

## ir_queue

[ir_queue.cpp](ir_queue.cpp) · [I06](../ranking.md#i06) · [I07](../ranking.md#i07) · [I08](../ranking.md#i08)

```text
post 2 1
poll 1 2
row=1 receipt=first-in-post
row=2 receipt=second-in-post
discarded=1 sibling-uploading=1 sibling-receipt=0
partial job error=malformed_response remote-id=
```

## ir_ranking

[ir_ranking.cpp](ir_ranking.cpp) · [I09](../ranking.md#i09) · [I10](../ranking.md#i10)

```text
with-cache notes=100 resolves=1 pages=1 rate=75.00% fetched=0 text=—
with-cache notes=200 resolves=1 pages=2 rate=37.50% fetched=0 text=—
without-cache notes=200 resolves=2 pages=2 rejected=Tachi resolved chart does not match the request
```

## ir_reconcile

[ir_reconcile.cpp](ir_reconcile.cpp) · [I02](../ranking.md#i02)

```text
100 rows per side, distinct scores, median 0.07 ms
100 rows per side, same score, median 0.43 ms
500 rows per side, distinct scores, median 0.35 ms
500 rows per side, same score, median 8.64 ms
1000 rows per side, distinct scores, median 0.73 ms
1000 rows per side, same score, median 41.00 ms
2000 rows per side, distinct scores, median 1.30 ms
2000 rows per side, same score, median 173.30 ms
```

## ir_retry

[ir_retry.cpp](ir_retry.cpp) · [I17](../ranking.md#i17) · [I18](../ranking.md#i18)

```text
claim: scheduled=0 pending=1 delivered=0 delivered-after-signal=1
missing-key: lookup-26-reached=1 wait-entries=0 pending=1
```

## ir_screen

[ir_screen.cpp](ir_screen.cpp) · [I20](../ranking.md#i20) · [I21](../ranking.md#i21) · [I22](../ranking.md#i22) · [I23](../ranking.md#i23)

```text
initial error=0 rows=2 visible=1 select-all=1 selected=1 upload=1
failed error=1 rows=2 visible=0 select-all=1 selected=1 upload=1
after-select error=1 rows=2 visible=0 select-all=1 selected=2 upload=1
preparation=2
initial error=0 rows=2 visible=1 select-all=1 selected=1 upload=1
empty error=0 rows=0 visible=0 select-all=0 selected=0 upload=0
after-select error=0 rows=0 visible=0 select-all=0 selected=0 upload=0
completed=0 fetched=[1 modern IR rows were omitted because durable facts disagreed.] displayed=[1 modern IR rows were omitted because durable facts disagreed.]
completed=1 fetched=[1 modern IR rows were omitted because durable facts disagreed.] displayed=[1 queued, 0 failed]
rows=64 omitted=3 shown=61 message=[1 modern IR rows were omitted because durable facts disagreed.]
rows=16416 omitted=0 shown=16384 message=[Only the newest saved IR candidates are shown.]
rows=16416 omitted=3 shown=16384 message=[1 modern IR rows were omitted because durable facts disagreed.]
unchanged=32 repeats=128 elapsed_us=58
unchanged=1024 repeats=128 elapsed_us=2635
unchanged=4096 repeats=128 elapsed_us=10971
unchanged=16384 repeats=128 elapsed_us=44595
```

## ir_service

[ir_service.cpp](ir_service.cpp) · [I03](../ranking.md#i03) · [I04](../ranking.md#i04) · [I13](../ranking.md#i13) · [I14](../ranking.md#i14)

```text
local=50000 pages=98 mirror=1 warning/error=[]
local=50001 pages=98 mirror=0 warning/error=[IR reconciliation candidate history is oversized]
snapshots=1024 oldest-present=1 penultimate-present=0 durable=1
due=0 statuses=0 mock-deliveries=0 healthy-pending=1
```

## judge_autoplay

[judge_autoplay.cpp](judge_autoplay.cpp) · [J14](../judgement.md#j14) · [J15](../judgement.md#j15) · [J16](../judgement.md#j16) · [J17](../judgement.md#j17)

```text
records=0 flip=0 left=0 right=13 2P=MIRROR exported flip=0
records=1 flip=0 left=0 right=9 2P=NORMAL exported flip=0
records=0 flip=1 left=14 right=1 2P=MIRROR exported flip=0
records=1 flip=1 left=0 right=9 2P=NORMAL exported flip=0
LR2 hcn=0 live=4/60/0 events=2 export=4/60/0 events=2 summary=4/60/800 MAX filter=1 FAILED filter=0
LR2 hcn=1 live=4/100/800 events=6 export=4/60/0 events=2 summary=4/60/800 MAX filter=1 FAILED filter=0
Beatoraja hcn=0 live=4/60/0 events=2 export=4/60/0 events=2 summary=4/60/800 MAX filter=1 FAILED filter=0
Beatoraja hcn=1 live=4/100/800 events=6 export=4/60/0 events=2 summary=4/60/800 MAX filter=1 FAILED filter=0
```

## judge_clock

[judge_clock.cpp](judge_clock.cpp) · [J01](../judgement.md#j01) · [J02](../judgement.md#j02) · [J03](../judgement.md#j03) · [J04](../judgement.md#j04)

```text
LR2 start=1000000 seek=0 CN=0 lag=0 EX=4 PG=2 BAD=0 POOR=0 gauge=100 samples=20,
LR2 start=0 seek=0 CN=0 lag=0 EX=2 PG=1 BAD=0 POOR=1 gauge=94 samples=20,
LR2 start=1000000 seek=1 CN=0 lag=0 EX=2 PG=1 BAD=0 POOR=1 gauge=94 samples=20,
LR2 start=1000000 seek=1 CN=1 lag=0 EX=2 PG=1 BAD=0 POOR=1 gauge=94 samples=20,
LR2 start=1000000 seek=0 CN=1 lag=0 EX=4 PG=2 BAD=0 POOR=0 gauge=100 samples=20,
LR2 start=1000000 seek=0 CN=1 lag=100001 EX=2 PG=1 BAD=1 POOR=0 gauge=96 samples=20,
Beatoraja start=1000000 seek=0 CN=0 lag=0 EX=4 PG=2 BAD=0 POOR=0 gauge=100 samples=20,20,20,100,100,
Beatoraja start=0 seek=0 CN=0 lag=0 EX=4 PG=2 BAD=0 POOR=0 gauge=100 samples=20,100,100,100,100,
Beatoraja start=1000000 seek=1 CN=0 lag=0 EX=4 PG=2 BAD=0 POOR=0 gauge=100 samples=20,100,100,100,100,
Beatoraja start=1000000 seek=1 CN=1 lag=0 EX=4 PG=2 BAD=0 POOR=0 gauge=100 samples=20,100,100,100,100,
Beatoraja start=1000000 seek=0 CN=1 lag=0 EX=4 PG=2 BAD=0 POOR=0 gauge=100 samples=20,20,20,100,100,
Beatoraja start=1000000 seek=0 CN=1 lag=100001 EX=4 PG=2 BAD=0 POOR=0 gauge=100 samples=20,20,20,100,100,
```

## judge_gauge

[judge_gauge.cpp](judge_gauge.cpp) · [J22](../judgement.md#j22) · [J23](../judgement.md#j23)

```text
LR2 start=0 initialFailed=1 survivalStopped=0 practiceComplete=1 EX=2 gauge=0
LR2 start=1 initialFailed=1 survivalStopped=0 practiceComplete=1 EX=2 gauge=0
LR2 start=2 initialFailed=0 survivalStopped=1 practiceComplete=0 EX=0 gauge=0
LR2 t=1211000 gauge=8 direct ticks=1 retry=0 worker ticks=1 retry=0
LR2 t=1270000 gauge=8 direct ticks=0 retry=1 worker ticks=1 retry=0
LR2 t=1430000 gauge=6 direct ticks=0 retry=1 worker ticks=0 retry=1
Beatoraja start=0 initialFailed=1 survivalStopped=0 practiceComplete=1 EX=2 gauge=0
Beatoraja start=1 initialFailed=0 survivalStopped=1 practiceComplete=0 EX=0 gauge=0
Beatoraja start=2 initialFailed=0 survivalStopped=1 practiceComplete=0 EX=0 gauge=0
Beatoraja t=1211000 gauge=8 direct ticks=1 retry=0 worker ticks=1 retry=0
Beatoraja t=1270000 gauge=8 direct ticks=0 retry=1 worker ticks=1 retry=0
Beatoraja t=1430000 gauge=6.5 direct ticks=0 retry=1 worker ticks=0 retry=1
```

## judge_long

[judge_long.cpp](judge_long.cpp) · [J12](../judgement.md#j12)

```text
LR2 adjacent split=1 passed=2 EX=4 PG=2 GR=0 GD=0 BAD=0 PR=0 terminal=1
LR2 adjacent split=0 passed=1 EX=2 PG=1 GR=0 GD=0 BAD=0 PR=0 terminal=1
Beatoraja adjacent split=1 passed=2 EX=4 PG=2 GR=0 GD=0 BAD=0 PR=0 terminal=1
Beatoraja adjacent split=0 passed=2 EX=4 PG=2 GR=0 GD=0 BAD=0 PR=0 terminal=1
5K late=150000 windowGood=0 passed=2 EX=3 PG=1 GR=1 GD=0 BAD=0 PR=0 terminal=1
5K late=150001 windowGood=1 passed=2 EX=2 PG=1 GR=0 GD=0 BAD=0 PR=1 terminal=1
5K late=183000 windowGood=1 passed=2 EX=2 PG=1 GR=0 GD=0 BAD=0 PR=1 terminal=1
5K late=183001 windowGood=1 passed=2 EX=2 PG=1 GR=0 GD=0 BAD=0 PR=1 terminal=1
5K late=200000 windowGood=1 passed=2 EX=2 PG=1 GR=0 GD=0 BAD=0 PR=1 terminal=1
7K late=150000 windowGood=0 passed=2 EX=3 PG=1 GR=1 GD=0 BAD=0 PR=0 terminal=1
7K late=150001 windowGood=0 passed=2 EX=3 PG=1 GR=1 GD=0 BAD=0 PR=0 terminal=1
7K late=183000 windowGood=1 passed=2 EX=2 PG=1 GR=0 GD=1 BAD=0 PR=0 terminal=1
7K late=183001 windowGood=1 passed=2 EX=2 PG=1 GR=0 GD=1 BAD=0 PR=0 terminal=1
7K late=200000 windowGood=1 passed=2 EX=2 PG=1 GR=0 GD=1 BAD=0 PR=0 terminal=1
9K late=150000 windowGood=0 passed=2 EX=3 PG=1 GR=1 GD=0 BAD=0 PR=0 terminal=1
9K late=150001 windowGood=1 passed=2 EX=2 PG=1 GR=0 GD=1 BAD=0 PR=0 terminal=1
9K late=183000 windowGood=1 passed=2 EX=2 PG=1 GR=0 GD=1 BAD=0 PR=0 terminal=1
9K late=183001 windowGood=1 passed=2 EX=2 PG=1 GR=0 GD=0 BAD=0 PR=1 terminal=1
9K late=200000 windowGood=1 passed=2 EX=2 PG=1 GR=0 GD=0 BAD=0 PR=1 terminal=1
```

## judge_replay

[judge_replay.cpp](judge_replay.cpp) · [J05](../judgement.md#j05) · [J06](../judgement.md#j06) · [J07](../judgement.md#j07) · [J08](../judgement.md#j08) · [J13](../judgement.md#j13)

```text
LR2 held-mine live EX=2 gauge=60 rank=0 history=2 -> replay EX=2 gauge=90 rank=300 history=1 matched=0 playable=1 score outcome facts differ
LR2 free-mine live EX=2 gauge=90 rank=800 history=1 -> replay EX=2 gauge=72 rank=0 history=2 matched=0 playable=1 score outcome facts differ
LR2 hcn live EX=4 gauge=100 rank=800 history=6 -> replay EX=4 gauge=60 rank=0 history=2 matched=0 playable=1 score outcome facts differ
LR2 miss live EX=2 gauge=100 rank=300 history=2 -> replay EX=2 gauge=94 rank=300 history=2 matched=0 playable=1 score outcome facts differ
LR2 preparation live EX=0 gauge=14 rank=0 history=1 -> replay EX=2 gauge=90 rank=300 history=1 matched=0 playable=1 score outcome facts differ
Beatoraja held-mine live EX=2 gauge=60 rank=0 history=2 -> replay EX=2 gauge=60 rank=0 history=2 matched=1 playable=1
Beatoraja free-mine live EX=2 gauge=90 rank=800 history=1 -> replay EX=2 gauge=90 rank=800 history=1 matched=1 playable=1
Beatoraja hcn live EX=4 gauge=100 rank=800 history=6 -> replay EX=4 gauge=100 rank=800 history=6 matched=1 playable=1
Beatoraja miss live EX=2 gauge=100 rank=300 history=2 -> replay EX=2 gauge=100 rank=300 history=2 matched=1 playable=1
Beatoraja preparation live EX=0 gauge=14 rank=0 history=1 -> replay EX=2 gauge=90 rank=300 history=1 matched=0 playable=1 score outcome facts differ
Beatoraja 7-hcn live EX=28 gauge=100 rank=800 history=4207 -> replay matched=0 playable=0 Replay input batch sink rejected input.
```

## judge_seek

[judge_seek.cpp](judge_seek.cpp) · [J18](../judgement.md#j18) · [J19](../judgement.md#j19) · [J20](../judgement.md#j20) · [J21](../judgement.md#j21)

```text
LR2 outside=0 EX=2 gauge=40
LR2 outside=1 EX=2 gauge=50 tick=1200001
Beatoraja outside=0 EX=2 gauge=40
Beatoraja outside=1 EX=2 gauge=50 tick=1200001
LR2 prefix=100 advance=100 preview=102 press=2 EX=2
Beatoraja prefix=100 advance=0 preview=102 press=2 EX=2
late POOR sort projection calls=200
identities=101 median_us=19.458
LR2 prefix=1000 advance=1000 preview=1002 press=2 EX=2
Beatoraja prefix=1000 advance=0 preview=1002 press=2 EX=2
late POOR sort projection calls=5964
identities=1001 median_us=154.166
LR2 prefix=10000 advance=10000 preview=10002 press=2 EX=2
Beatoraja prefix=10000 advance=0 preview=10002 press=2 EX=2
late POOR sort projection calls=99428
identities=10001 median_us=1143.92
LR2 prefix=50000 advance=50000 preview=50002 press=2 EX=2
Beatoraja prefix=50000 advance=0 preview=50002 press=2 EX=2
late POOR sort projection calls=597450
identities=50001 median_us=3728.54
```

## judge_worker

[judge_worker.cpp](judge_worker.cpp) · [J09](../judgement.md#j09) · [J10](../judgement.md#j10) · [J11](../judgement.md#j11)

```text
LR2 terminal=0 published=0 transactions=0
LR2 terminal=1 published=71 transactions=0
Beatoraja terminal=0 published=0 transactions=0
Beatoraja terminal=1 published=73 transactions=0
forceFinish=0 bad=6300000 passed=1 poor=1 gauge=0 rank=0
forceFinish=1 bad=6300000 passed=0 poor=0 gauge=100 rank=600
samples=240 buffers=3 gauges=9 capacity growths=2133
```

## kombo

[kombo.cpp](kombo.cpp) · [R08](../records.md#r08) · [R09](../records.md#r09) · [R10](../records.md#r10)

```text
kombo days=1 advance_ms=4.2e-05 bytes=2892 mean_load_record_save_ms=0.239958
kombo days=90 advance_ms=1.59862 bytes=193619 mean_load_record_save_ms=6.74411
kombo days=180 advance_ms=4.88808 bytes=386489 mean_load_record_save_ms=8.87724
kombo days=365 advance_ms=15.1115 bytes=782944 mean_load_record_save_ms=17.4223
kombo days=730 advance_ms=61.6743 bytes=1565139 mean_load_record_save_ms=34.2462
version 7 refused
version 6.5 accepted as 6
version 4294967302 accepted as 6
```

## lamp

[lamp.cpp](lamp.cpp) · [R16](../records.md#r16)

```text
prior selector lamp=50
-1 earned=10
50 earned=0
builtin:personal-goals earned=0
```

## lang_catalog

[lang_catalog.py](lang_catalog.py) · [H13](../localization.md#h13)

```text
정렬 전 [['test.zulu.label', 'Zulu', 'Zulu-ko', 'Zulu-ja', 'Zulu-CN', 'Zulu-TW'], ['test.alpha.label', 'Alpha', 'Alpha-ko', 'Alpha-ja', 'Alpha-CN', 'Alpha-TW']]
정렬 후 [['test.alpha.label', 'Alpha', 'Zulu-ko', 'Zulu-ja', 'Zulu-CN', 'Zulu-TW'], ['test.zulu.label', 'Zulu', 'Alpha-ko', 'Alpha-ja', 'Alpha-CN', 'Alpha-TW']]
기존 표 보존 True
```

## lang_input

[lang_input.cpp](lang_input.cpp) · [H03](../localization.md#h03) · [H04](../localization.md#h04) · [H05](../localization.md#h05) · [H06](../localization.md#h06) · [H07](../localization.md#h07) · [H08](../localization.md#h08) · [H09](../localization.md#h09) · [H10](../localization.md#h10) · [H11](../localization.md#h11)

```text
문서 1 오류 0
문서 0 오류 1 No such file or directory
문서 1 오류 0
검색 [オーディオ カウントイン] 1
검색 [オーディオ　カウントイン] 0
검색 [オーディオ] 13
검색 [オーディオ] 0
검색 [Ａｕｄｉｏ] 0
검색 [Audio] 4
버튼 [Club Beat] 현재 번역 [클럽 비트]
실패 후 선택 0 1 적용된 한국어 1
선택 후 시작 저장 2
[a b] 한 글자 [a ] 뒤에서 한 단어 [] 앞에서 한 단어 []
[a ab] 한 글자 [a a] 뒤에서 한 단어 [a ] 앞에서 한 단어 []
[ab c] 한 글자 [ab ] 뒤에서 한 단어 [] 앞에서 한 단어 [ c]
[ab cd] 한 글자 [ab c] 뒤에서 한 단어 [ab ] 앞에서 한 단어 [ cd]
[가 나] 한 글자 [가 ] 뒤에서 한 단어 [] 앞에서 한 단어 []
[가　나다] 한 글자 [가　나] 뒤에서 한 단어 [] 앞에서 한 단어 []
[가] 한 글자 [ᄀ] 뒤에서 한 단어 [] 앞에서 한 단어 []
[が] 한 글자 [] 뒤에서 한 단어 [] 앞에서 한 단어 []
[が] 한 글자 [か] 뒤에서 한 단어 [] 앞에서 한 단어 []
[👨‍👩‍👦] 한 글자 [👨‍👩‍] 뒤에서 한 단어 [] 앞에서 한 단어 []
엔터 1 1
종료 2 0
[AVAVAVAVAVAVAVAVAV] 끝 클릭 [AVAVAVAVAVAVAVAVA|Vz]
[iiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiii] 끝 클릭 [iiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiii|z]
[가나다라마바사] 끝 클릭 [가나다라마바사|z]
```

## lang_links

[lang_links.cpp](lang_links.cpp) · [H01](../localization.md#h01)

```text
https://example.invalid/a　次の説明
  링크 [https://example.invalid/a　次の説明]
  유지 [https://example.invalid/a　次の説明]
https://example.invalid/a 다음 설명
  링크 [https://example.invalid/a 다음]
  유지 [https://example.invalid/a 다음 ]
  번역 [설명]
https://example.invalid/a　https://example.invalid/b
  링크 [https://example.invalid/a　https://example.invalid/b]
  유지 [https://example.invalid/a　https://example.invalid/b]
https://example.invalid/a 日本語
  링크 [https://example.invalid/a]
  유지 [https://example.invalid/a ]
  번역 [日本語]
https://example.invalid/日本語
  링크 [https://example.invalid/日本語]
  유지 [https://example.invalid/日本語]
https://example.invalid/a。説明
  링크 [https://example.invalid/a]
  유지 [https://example.invalid/a]
  번역 [。説明]
https://example.invalid/a。説明 https://example.invalid/b
  링크 [https://example.invalid/a]
  링크 [https://example.invalid/b]
  유지 [https://example.invalid/a]
  번역 [。説明]
  유지 [ https://example.invalid/b]
```

## lang_numbers

[lang_numbers.py](lang_numbers.py) · [H18](../localization.md#h18) · [H19](../localization.md#h19) · [H20](../localization.md#h20) · [H21](../localization.md#h21) · [H22](../localization.md#h22) · [H23](../localization.md#h23)

```text
1.5h 5400000000μs
1,5h 18060000000μs
1h,30m 5400000000μs
1..5h 1860000000μs
0.0000001s 0μs
0s Sleep timer duration must be positive.
1시간 Invalid sleep timer duration.
입력 [150] 적용 150.000000
입력 [１５０] 적용 없음
입력 [150.5] 적용 150.500000
입력 [150,5] 적용 없음
입력 [0x80] 적용 128.000000
이름 [ ] 화면·저장 전 바이트 0 0
이름 [　] 화면·저장 전 바이트 3 3
이름 [ ] 화면·저장 전 바이트 2 2
이름 [　곡　] 화면·저장 전 바이트 9 9
이름 [곡] 화면·저장 전 바이트 3 3
1 입력 뒤 1 ~ 120
8 입력 뒤 1 ~ 1208
0 입력 뒤 1 ~ 12080
한 번에 입력 120 ~ 180
1 tracks
1 tracks
A · 1 lists · 1 tracks
```

## legacy_passes

[legacy_passes.cpp](legacy_passes.cpp) · [V28](../replay.md#v28)

```text
rows=1
CREATE INDEX IF NOT EXISTS idx_course_replays_key_id ON page_misses=1 scan=0 vm=36
CREATE UNIQUE INDEX idx_replays_attempt_id ON replays(a page_misses=1 scan=0 vm=29
SELECT id,chart_path,chart_md5,chart_sha256,chart_title page_misses=0 scan=0 vm=25
SELECT id,course_id,course_key,course_name,course_group page_misses=0 scan=0 vm=26
DROP TABLE course_replays page_misses=0 scan=57 vm=213
DROP TABLE replays page_misses=0 scan=54 vm=204
verified 1 chart and course summaries each
rows=10000
CREATE INDEX IF NOT EXISTS idx_course_replays_key_id ON page_misses=219 scan=0 vm=100026
CREATE UNIQUE INDEX idx_replays_attempt_id ON replays(a page_misses=456 scan=0 vm=30026
SELECT id,chart_path,chart_md5,chart_sha256,chart_title page_misses=455 scan=9999 vm=180007
SELECT id,course_id,course_key,course_name,course_group page_misses=221 scan=9999 vm=190007
DROP TABLE course_replays page_misses=247 scan=57 vm=213
DROP TABLE replays page_misses=458 scan=54 vm=204
verified 10000 chart and course summaries each
```

## legacy_resume

[legacy_resume.cpp](legacy_resume.cpp) · [V27](../replay.md#v27)

```text
original=2351104
stop=1 chart=1 course=1 staged=2351104
stop=0 chart=1 course=1 staged=2351104
final=262144 version=21 chart=1 course=1
remaining ".tmp-shm"=32768
remaining ".tmp-wal"=0
remaining ".tmp"=2351104
```

## life_display

[life_display.cpp](life_display.cpp) · [E07](../lifecycle.md#e07) · [E08](../lifecycle.md#e08)

```text
vsync=1 msaa=-1 preview=1 applied=1 before=1920x1080 max=1 after=1280x720 max=0 sizeCalls=1 positionCalls=1
vsync=0 msaa=4 preview=1 applied=1 before=1920x1080 max=1 after=1280x720 max=0 sizeCalls=1 positionCalls=1
add=1 native=2 manager=1 unsupported=1 failedRolledBack=0
add=0 native=1 manager=2 unsupported=0 failedRolledBack=1
```

## life_events

[life_events.cpp](life_events.cpp) · [E02](../lifecycle.md#e02) · [E03](../lifecycle.md#e03) · [E04](../lifecycle.md#e04) · [E05](../lifecycle.md#e05) · [E06](../lifecycle.md#e06) · [E13](../lifecycle.md#e13) · [E15](../lifecycle.md#e15) · [E23](../lifecycle.md#e23) · [E25](../lifecycle.md#e25)

```text
cap=1 remainingAt1ms=999.000 ms
cap=5 remainingAt1ms=199.000 ms
cap=60 remainingAt1ms=15.667 ms
ios type=103 foregroundEvent=0 active=0
ios type=104 foregroundEvent=0 active=0
ios type=105 foregroundEvent=1 active=0
ios type=20e foregroundEvent=1 active=0
ios type=106 foregroundEvent=1 active=1
noopRecovery=1 checkingFrames=2 beforeWorker=2
overflow=1 gained=0 foreground=1
drained unbounded=10000 batched=1
requireVulkan=1 created=0 error=Vulkan support is either not configured in SDL or not available in current SDL video driver (dummy) or platform
requireVulkan=0 created=1 error=
fixedMobile=0 ticks=100 elapsed=148.771 ms pumps=100
fixedMobile=1 ticks=100 elapsed=0.002 ms pumps=0
wait(1000) idle=10 elapsed=210.286 ms
event=104 active=0 canPresent=0 stopped=1
event=20e active=1 canPresent=1 stopped=1
event=106 active=1 canPresent=1 stopped=0
event=100 active=0 canPresent=0 stopped=1
event=202 active=1 canPresent=1 stopped=1
```

## life_preload

[life_preload.cpp](life_preload.cpp) · [E10](../lifecycle.md#e10) · [E11](../lifecycle.md#e11) · [E19](../lifecycle.md#e19) · [E20](../lifecycle.md#e20)

```text
firstCacheCheck=0 stillLoading=0 finalCacheCheck=1
recordBytes=752 independentHashCopies=120
samePath=0 active=0 delivered=b
samePath=0 active=1 delivered=b
samePath=1 active=0 delivered=a
samePath=1 active=1 delivered=a
promote=0 elapsed=124.553 ms
promote=1 elapsed=0.036 ms
```

## life_restore

[life_restore.cpp](life_restore.cpp) · [E28](../lifecycle.md#e28)

```text
folderHasChart=0 clearIntent=1 depth=0 selected=folder
folderHasChart=0 clearIntent=0 depth=1 selected=song
```

## life_scenes

[life_scenes.cpp](life_scenes.cpp) · [E01](../lifecycle.md#e01) · [E17](../lifecycle.md#e17) · [E26](../lifecycle.md#e26)

```text
respectOwner=0 selectorActive=0 retained=1
respectOwner=1 selectorActive=1 retained=0
consume=0 opens=2 ownerActive=0
consume=1 opens=1 ownerActive=1
starts=1 listenWhilePaused=0 viewerActive=1 retained=0 storageAllowed=1
starts=2 listenWhilePaused=0 viewerActive=1 retained=1 storageAllowed=0
starts=1 listenWhilePaused=1 viewerActive=1 retained=0 storageAllowed=1
```

## life_session

[life_session.cpp](life_session.cpp) · [E27](../lifecycle.md#e27)

```text
Can't use chart database session: database is locked
ready=1 openedDuringLock=0 openedAfterUnlock=1
```

## native_blocks

[native_blocks.mm](native_blocks.mm) · [N22](../native.md#n22)

```text
reference=second value=first
```

## native_document

[native_document.py](native_document.py) · [N23](../native.md#n23) · [N24](../native.md#n24) · [N25](../native.md#n25) · [N26](../native.md#n26)

```text
normal result=__OK__ commits=1 bytes=new
alreadyUsed result=__ERROR__:java.io.IOException: Refusing to overwrite a non-empty export destination. commits=0 bytes=old
nullDescriptor result=__CANCELLED__ commits=0 bytes=
closeError result=__OK__ commits=1 bytes=new
lateWrite result=__OK__ commits=1 bytes=new
shortRead reported=100 staged=3
```

## native_readme

[native_readme.cpp](native_readme.cpp) · [N29](../native.md#n29) · [N30](../native.md#n30) · [N31](../native.md#n31)

```text
text=www. link=https://www
text=www... link=https://www
text=mailto:www.example.org link=https://www.example.org
input=425984 parts=1 high=0 payload=852274 median_ms=7.463
input=425984 parts=1 high=1 payload=426250 median_ms=2.043
input=425984 parts=32768 high=0 payload=1818901 median_ms=23.304
input=425984 parts=32768 high=1 payload=426250 median_ms=1.485
closers=4096 preserved=20 median_ms=2.821
closers=8192 preserved=20 median_ms=10.976
closers=16384 preserved=20 median_ms=43.710
closers=32768 preserved=20 median_ms=173.451
```

## native_saf

[native_saf.py](native_saf.py) · [N12](../native.md#n12) · [N13](../native.md#n13) · [N14](../native.md#n14)

```text
loading scan: 0
ready scan: 0 queries=1
after clear: 1
loading prewarm: 1
ready lookup: 0
prewarm=100000 transient=100000 directoryRetained=false
ten case differences, extra queries=10
```

## native_storage

[native_storage.java](native_storage.java) · [N04](../native.md#n04) · [N09](../native.md#n09) · [N10](../native.md#n10)

```text
move complete=true lists=2 oldCopied=true lateSource=false lateCopied=false
reserve and close 100 siblings 42.71 ms
reserve and close 500 siblings 528.34 ms
reserve and close 1000 siblings 1582.32 ms
reserve and close 2000 siblings 9292.82 ms
path checks 100 files at depth 1 12.53 ms
path checks 100 files at depth 4 39.61 ms
path checks 100 files at depth 12 160.20 ms
path checks 100 files at depth 24 714.73 ms
```

## opt_display

[opt_display.cpp](opt_display.cpp) · [S08](../settings.md#s08) · [S10](../settings.md#s10) · [S11](../settings.md#s11)

```text
focus=0 failed=0 sceneResult=0 pending=0 restored=1 saves=0
focus=0 failed=1 sceneResult=0 pending=0 restored=0 saves=0
focus=1 failed=0 sceneResult=0 pending=0 restored=1 saves=0
focus=1 failed=1 sceneResult=0 pending=0 restored=0 saves=0
seconds=0 kept=1 saves=1
saveFailures=2 audioApplied=1 displayApplied=1 audioMessage= displayMessage=
```

## opt_numeric

[opt_numeric.cpp](opt_numeric.cpp) · [S18](../settings.md#s18)

```text
input=0 gameplay=0 player=0 diagnostics=0
input=1 gameplay=1 player=1 diagnostics=0
input=2 gameplay=0 player=0 diagnostics=1
input=257 gameplay=1 player=1 diagnostics=0
input=-255 gameplay=1 player=1 diagnostics=0
```

## opt_preview

[opt_preview.cpp](opt_preview.cpp) · [S15](../settings.md#s15) · [S16](../settings.md#s16) · [S19](../settings.md#s19)

```text
mode=4 notes=48 invisible=0
mode=-5 notes=60 invisible=0
mode=5 notes=72 invisible=0
mode=6 notes=72 invisible=0
mode=-7 notes=84 invisible=0
mode=7 notes=96 invisible=0
mode=8 notes=96 invisible=0
mode=9 notes=108 invisible=0
mode=10 notes=144 invisible=0
mode=14 notes=192 invisible=0
mode=24 notes=312 invisible=0
mode=48 notes=624 invisible=0
denim 48K 32=12288 visualNotes=12288 stateSize=24 bytes=294912
```

## opt_store

[opt_store.cpp](opt_store.cpp) · [S01](../settings.md#s01) · [S02](../settings.md#s02) · [S04](../settings.md#s04) · [S05](../settings.md#s05)

```text
landscape mode=4 width=11
landscape mode=-5 width=11
landscape mode=5 width=11
landscape mode=6 width=11
landscape mode=-7 width=11
landscape mode=7 width=11
landscape mode=8 width=11
landscape mode=9 width=8
landscape mode=10 width=11
landscape mode=14 width=11
landscape mode=24 width=8
landscape mode=48 width=8
portrait mode=4 width=11
portrait mode=-5 width=11
portrait mode=5 width=11
portrait mode=6 width=11
portrait mode=-7 width=11
portrait mode=7 width=11
portrait mode=8 width=11
portrait mode=9 width=8
portrait mode=10 width=11
portrait mode=14 width=11
portrait mode=24 width=8
portrait mode=48 width=8
5K copy=6
5K source=10
saved URLs=256 diagnostics=0
BGA=0 display=2 #72=0 #73=1
BGA=1 display=3 #72=1 #73=2
autoSaveReplay= 10 -5 1 13 diagnostics=0
```

## pb_cost

[pb_cost.cpp](pb_cost.cpp) · [Q08](../playback.md#q08) · [Q09](../playback.md#q09) · [Q10](../playback.md#q10)

```text
display=0 positions=4 sorted=1
score=4000 edges=4000 audio=8001 no-op=8001 used=320040 reserved=327680 sounds=2000 same=1
retry events=4000/288000 touches=100000/3200000 total=3808040 option-has-replay=0
```

## pb_modes

[pb_modes.cpp](pb_modes.cpp) · [Q12](../playback.md#q12) · [Q13](../playback.md#q13)

```text
Beatoraja 7/7 [] profile=3 stage-replay=1 continuation=1 profile=3 stage-replay=1 continuation=1 course-profile=1 agrees=0 resolved-agrees=1 ready=0 missing=1 reopen-diagnostic=The saved course result has no replay file reference. saved=1 reloaded=8 score-rows=1 references=0 attached=0 store-diagnostic=replay omitted: course replay stage setup differs from the saved result EX=8 replay=1 diagnostic= results=2 diagnostic=
Beatoraja 7/5 [] profile=3 stage-replay=1 continuation=1 profile=2 stage-replay=0 continuation=0 ready=0 missing=1 reopen-diagnostic=The saved course result has no replay file reference. saved=1 reloaded=8 score-rows=1 references=0 attached=0 store-diagnostic= EX=8 replay=0 diagnostic=raw replay input capture was unavailable at stage 2 results=2 diagnostic=Modern course continuation rejected the completed stage.
Beatoraja 7/9 [] profile=3 stage-replay=1 continuation=1 profile=4 stage-replay=0 continuation=0 ready=0 missing=1 reopen-diagnostic=The saved course result has no replay file reference. saved=1 reloaded=8 score-rows=1 references=0 attached=0 store-diagnostic= EX=8 replay=0 diagnostic=raw replay input capture was unavailable at stage 2 results=2 diagnostic=Modern course continuation rejected the completed stage.
Beatoraja 7/9 ["gauge_7k"] profile=3 stage-replay=1 continuation=1 profile=3 stage-replay=1 continuation=1 course-profile=3 agrees=1 resolved-agrees=1 ready=1 missing=0 reopen-diagnostic= saved=1 reloaded=8 score-rows=1 references=1 attached=1 store-diagnostic= EX=8 replay=1 diagnostic= results=2 diagnostic=
Beatoraja 7/7 ["ln"] profile=3 stage-replay=1 continuation=1 profile=3 stage-replay=1 continuation=1 course-profile=1 agrees=0 resolved-agrees=1 ready=0 missing=1 reopen-diagnostic=The saved course result has no replay file reference. saved=1 reloaded=8 score-rows=1 references=0 attached=0 store-diagnostic=replay omitted: course replay stage setup differs from the saved result EX=8 replay=1 diagnostic= results=2 diagnostic=
Beatoraja 7/7 ["gauge_7k"] profile=3 stage-replay=1 continuation=1 profile=3 stage-replay=1 continuation=1 course-profile=3 agrees=1 resolved-agrees=1 ready=1 missing=0 reopen-diagnostic= saved=1 reloaded=8 score-rows=1 references=1 attached=1 store-diagnostic= EX=8 replay=1 diagnostic= results=2 diagnostic=
LR2 7/7 [] profile=6 stage-replay=1 continuation=1 profile=6 stage-replay=1 continuation=1 course-profile=1 agrees=0 resolved-agrees=1 ready=0 missing=1 reopen-diagnostic=The saved course result has no replay file reference. saved=1 reloaded=8 score-rows=1 references=0 attached=0 store-diagnostic=replay omitted: course replay stage setup differs from the saved result EX=8 replay=1 diagnostic= results=2 diagnostic=
LR2 7/9 [] profile=6 stage-replay=1 continuation=1 profile=6 stage-replay=1 continuation=1 course-profile=1 agrees=0 resolved-agrees=1 ready=0 missing=1 reopen-diagnostic=The saved course result has no replay file reference. saved=1 reloaded=8 score-rows=1 references=0 attached=0 store-diagnostic=replay omitted: course replay stage setup differs from the saved result EX=8 replay=1 diagnostic= results=2 diagnostic=
LR2 7/7 ["gauge_lr2"] profile=6 stage-replay=1 continuation=1 profile=6 stage-replay=1 continuation=1 course-profile=6 agrees=1 resolved-agrees=1 ready=1 missing=0 reopen-diagnostic= saved=1 reloaded=8 score-rows=1 references=1 attached=1 store-diagnostic= EX=8 replay=1 diagnostic= results=2 diagnostic=
```

## pb_path

[pb_path.cpp](pb_path.cpp) · [Q01](../playback.md#q01)

```text
first="moved.bms" stale=0 replay="before.bms" selected=1 restart=0
replacement-policy=0
```

## pb_watch

[pb_watch.cpp](pb_watch.cpp) · [Q02](../playback.md#q02) · [Q03](../playback.md#q03) · [Q04](../playback.md#q04) · [Q05](../playback.md#q05) · [Q06](../playback.md#q06) · [Q07](../playback.md#q07)

```text
pms-head events 850000/0/3/1 860000/1/6/0 1000000/0/0/1 1500000/1/0/1 1500000/1/6/0 2183001/2/5/0 3183001/2/5/0 bad-visual-played=1 held=0 EX=2/2 bad=1/0 passed=3/3 history=4/4 first=28/28 hard=75.15/80 ending=0
pms-tap events 850000/0/3/1 860000/1/6/0 1000000/0/0/1 1500000/1/6/0 2183001/2/5/0 3183001/2/5/0 bad-visual-played=1 held=0 EX=2/2 bad=1/1 passed=3/3 history=4/4 first=28/28 hard=75.15/75.15 ending=0
pms-tail events 1000000/0/0/1 1250000/1/6/0 1450000/1/3/0 2183001/2/5/0 3183001/2/5/0 held=0 EX=2/2 bad=1/1 passed=4/3 history=4/4 first=80/80 hard=75/75 ending=0
hold events 1000000/0/0/1 1500000/1/0/1 1900000/1/6/0 2210001/2/5/0 3210001/2/5/0 held=0 EX=2/2 bad=0/0 passed=3/3 history=3/4 first=86.6667/20 hard=80/80 ending=0
scratch events 1000000/0/0/1 1250000/0/0/1 1300000/1/6/1 1900000/1/6/0 8000000/2/5/0 8000000/2/5/0 held=0 EX=4/4 bad=0/0 passed=4/4 history=4/4 first=70/70 hard=0/0 ending=0
mine events 1000000/0/0/1 1350001/3/6/1 1500000/1/6/0 2210001/2/5/0 3210001/2/5/0 held=0 EX=2/2 bad=0/0 passed=3/3 history=4/3 first=86.6667/56.6667 hard=50/80 ending=0
hazard events 1000000/0/3/1 1000000/0/0/1 held=0 EX=2/0 bad=1/1 passed=2/1 history=2/1 first=0/0 hard=40.1/40 ending=1
```

## pkg_import

[pkg_import.cpp](pkg_import.cpp) · [K24](../skin.md#k24) · [K26](../skin.md#k26)

```text
zip bytes=1048985
archive entries=1 files=3 copy chunks=17 hash chunks=34 callbacks=26 before first staged file=4 before last hash=22
event=Inspecting skin files — 100% (40 B / 40 B) • 1 file
event=Inspecting skin files — 100% (49 B / 49 B) • 2 files
event=Inspecting skin files — 100% (1.0 MB / 1.0 MB) • 3 files
event=Inspecting skin files — 100% (1.0 MB / 1.0 MB) • 3 files
event=Copying skin files — 100% (1.0 MB / 1.0 MB) • 2 files
event=Inspecting skin files — 100% (1.0 MB / 1.0 MB) • 3 files
event=Validating skin — 100% (1.0 MB / 1.0 MB) • 3 files
discarded=1
folder entries=1 files=3 copy chunks=0 hash chunks=0 callbacks=4 before first staged file=4 before last hash=-1
event=Inspecting skin files — 100% (1.0 MB / 1.0 MB) • 3 files
event=Validating skin — 100% (1.0 MB / 1.0 MB) • 3 files
discarded=1
copy cancellation=1 prepared=0
```

## pkg_recovery

[pkg_recovery.cpp](pkg_recovery.cpp) · [K23](../skin.md#k23) · [K25](../skin.md#k25)

```text
prepared="import-1" cleanup=1 journal=0
normal discard path remains=0
package=import-2 staging="import-2" old packages=0 published=0 skin_package_collision
package=import-2 staging="import-3" old packages=0 published=1
restart 1 rows before rescan=0 rows after rescan=1 package=import-1 usable=1
restart 2 rows before rescan=1 rows after rescan=1 package=import-1 usable=1
```

## pointers

[pointers.cpp](pointers.cpp) · [G01](../play.md#g01) · [M01](../media.md#m01) · [M02](../media.md#m02) · [M03](../media.md#m03)

```text
mouse 1 down 2 up 2
mouse 3 down 0 up 2
mouse 2 down 0 up 2
pressed 2, items replaced, release activated 22
ordered value 0 offset 20
main-loop order value 2 offset 0
second contact value 3 offset 40
```

## profile_export

[profile_export.cpp](profile_export.cpp) · [R24](../records.md#r24)

```text
current valid=1 success=1 output=1
older-settings valid=1 success=0 output=0 manifest and JSON component versions do not match
older-input valid=1 success=0 output=0 manifest and JSON component versions do not match
both valid=1 success=0 output=0 manifest and JSON component versions do not match
current-again valid=1 success=1 output=1
```

## profile_switch

[profile_switch.cpp](profile_switch.cpp) · [R25](../records.md#r25)

```text
deny=0 activated=1 switched=0 activeOther=0 scoresOriginal=1 replaysOriginal=1 retrySuccess=0 activatedAgain=1 databaseAgrees=1
deny=1 activated=1 switched=0 activeOther=1 scoresOriginal=1 replaysOriginal=1 retrySuccess=1 activatedAgain=0 databaseAgrees=0
```

## profiles

[profiles.cpp](profiles.cpp) · [R13](../records.md#r13) · [R14](../records.md#r14) · [R15](../records.md#r15)

```text
one-settings backup valid=1 validate=8 startup=0 active=new visible=1 original exists=1
two-settings backup valid=1 validate=8 startup=0 active=first visible=1 original exists=1
one-lock validate=8 startup=0 active=new visible=1 after unlock=new visible=2 original exists=1
two-lock validate=8 startup=0 active=first visible=1 after unlock=first visible=2 original exists=1
bootstrap validate=0 startup=0 active=first visible=2 damaged backup=1 original exists=1
```

## proj_scroll

[proj_scroll.cpp](proj_scroll.cpp) · [G02](../play.md#g02) · [G03](../play.md#g03) · [G04](../play.md#g04) · [G05](../play.md#g05) · [G06](../play.md#g06) · [G07](../play.md#g07) · [G08](../play.md#g08) · [G09](../play.md#g09)

```text
time=-1500000 past=0 dst2=0 scroll=-0.75 notes=2 (6,0.25,0) (7,0.5,0)
time=-500000 past=0 dst2=0 scroll=-0.25 notes=3 (5,0.25,0) (6,0.25,0) (7,0.5,0)
time=-250000 past=0 dst2=0 scroll=-0.125 notes=3 (5,0.125,0) (6,0.25,0) (7,0.5,0)
time=0 past=0 dst2=0 scroll=0 notes=3 (5,0,0) (6,0.25,0) (7,0.5,0)
time=50000 past=0 dst2=0 scroll=0.025 notes=2 (6,0.225,0) (7,0.475,0)
time=50000 past=1 dst2=0 scroll=0.025 notes=2 (6,0.225,0) (7,0.475,0)
time=50000 past=1 dst2=0 scroll=0.025 notes=3 (5,-0.025,0) (6,0.225,0) (7,0.475,0)
time=-1 past=0 dst2=1 scroll=-5e-07 notes=3 (5,5e-07,0) (6,0.25,0) (7,0.5,0)
time=0 past=0 dst2=1 scroll=0 notes=4 (5,0,0) (6,0.25,0) (7,0.5,0) (5,0,1)
time=1 past=0 dst2=1 scroll=5e-07 notes=3 (6,0.25,0) (7,0.5,0) (5,0,1)
time=500000 past=0 dst2=1 scroll=0.25 notes=5 (6,0,0) (7,0.25,0) (8,0.5,0) (6,0,1) (5,0,1)
time=500001 past=0 dst2=1 scroll=0.250001 notes=4 (7,0.25,0) (8,0.5,0) (6,0,1) (5,0,1)
rows=65 dst2=0 cursor=0 us=0.375 sink=9
rows=65 dst2=1 cursor=0 us=4.792 sink=18
rows=257 dst2=0 cursor=0 us=0.292 sink=9
rows=257 dst2=1 cursor=0 us=40.375 sink=18
rows=1025 dst2=0 cursor=0 us=0.333 sink=9
rows=1025 dst2=1 cursor=0 us=724.833 sink=18
rows=2049 dst2=0 cursor=0 us=0.334 sink=9
rows=2049 dst2=1 cursor=0 us=2848.92 sink=18
long=0 rows=144 dst2=0 cursor=120 us=3.5 sink=145
long=1 rows=144 dst2=0 cursor=0 us=9.958 sink=145
long=0 rows=528 dst2=0 cursor=504 us=2.583 sink=145
long=1 rows=528 dst2=0 cursor=0 us=30.625 sink=145
long=0 rows=2064 dst2=0 cursor=2040 us=2.709 sink=145
long=1 rows=2064 dst2=0 cursor=0 us=102.583 sink=145
speed=1 rxhs=200 notes=2 (capture=37.5 lowered=37.5) (capture=87.5 lowered=87.5)
speed=0 rxhs=0 notes=3 (capture=0 lowered=0.1875) (capture=0 lowered=0.4375) (capture=0 lowered=0.6875)
speed=-1 rxhs=-200 notes=3 (capture=-37.5 lowered=0.1875) (capture=-87.5 lowered=0.4375) (capture=-137.5 lowered=0.6875)
constant=1 scroll=1 rows=512 dst2=0 cursor=0 us=1.834 sink=82
constant=1 scroll=0 rows=512 dst2=0 cursor=0 us=23.5 sink=82
constant=1 scroll=1 rows=2048 dst2=0 cursor=0 us=1.875 sink=82
constant=1 scroll=0 rows=2048 dst2=0 cursor=0 us=95.084 sink=82
constant=1 scroll=1 rows=8192 dst2=0 cursor=0 us=1.958 sink=82
constant=1 scroll=0 rows=8192 dst2=0 cursor=0 us=386.333 sink=82
```

## recommendations

[recommendations.cpp](recommendations.cpp) · [R27](../records.md#r27)

```text
1000 overview rows=1 steps=69096 ranked=68096
1000 one-count rows=1 steps=68157 ranked=67101
1000 one-page rows=1 steps=70167 ranked=69211
1000 one-missing rows=0 steps=68100 ranked=67044
10000 overview rows=1 steps=681096 ranked=680096
10000 one-count rows=1 steps=671157 ranked=670101
10000 one-page rows=1 steps=691167 ranked=690211
10000 one-missing rows=0 steps=671100 ranked=670044
50000 overview rows=1 steps=3401096 ranked=3400096
50000 one-count rows=1 steps=3351157 ranked=3350101
50000 one-page rows=1 steps=3451167 ranked=3450211
50000 one-missing rows=0 steps=3351100 ranked=3350044
```

## records

[records.cpp](records.cpp) · [R02](../records.md#r02) · [R03](../records.md#r03) · [R04](../records.md#r04)

```text
replacement best=190 lamp=300 cache=-1
moved replacement best present=0
CN selector=300 goal lamp=-1 CN goal accepted=1
goal hashes=10 statements=58 best queries=20 ms=9.98908
goal hashes=100 statements=418 best queries=200 ms=74.9775
goal hashes=500 statements=2018 best queries=1000 ms=361.766
```

## res_analysis

[res_analysis.cpp](res_analysis.cpp) · [U16](../results.md#u16)

```text
Timing · n 1 · Miss 0 · Mean +7.0 ms · SD +0.0 ms · Median +7.0 ms
Loop 2 · Group 1
Timing · n 2 · Miss 0 · Mean +1.0 ms · SD +6.0 ms · Median +1.0 ms
Aggregate · Group 1 · 100% Pitch Shift · Judge 100% · 2 loops
```

## res_graph

[res_graph.cpp](res_graph.cpp) · [U15](../results.md#u15) · [U18](../results.md#u18)

```text
present=79 strips=2 final index=79 final value=95 last segment index=77 last marker index=79
present=80 strips=2 final index=80 final value=95 last segment index=78 last marker index=78
point bytes=24 segment bytes=48 strip count=1 strip reserved bytes=3145728 segments=99999 segment reserved bytes=6291456 markers=40 marker reserved bytes=1536
```

## res_png

[res_png.cpp](res_png.cpp) · [U02](../results.md#u02) · [U04](../results.md#u04)

```text
full 10578
limit 10577 wrote 10577 ok 1 msg=[]
limit 5289 wrote 5289 ok 0 msg=[Failed to write result image file]
limit 1 wrote 1 ok 0 msg=[Failed to write result image file]
first blue before normalization 1 after 4
1920x1080 pixels+rgba+bound 25715036
3840x2160 pixels+rgba+bound 102855224
```

## res_records

[res_records.cpp](res_records.cpp) · [U05](../results.md#u05) · [U06](../results.md#u06) · [U07](../results.md#u07) · [U08](../results.md#u08) · [U09](../results.md#u09) · [U10](../results.md#u10)

```text
RANDOM / MIRROR in RANDOM: 0
RANDOM / MIRROR in MIRROR: 0
RANDOM / MIRROR in NORMAL: 1
195/200 row=AAA filter AAA=0 MAX -=1
lc:1 local=1 title=IR Record badge=0
lco:2 local=1 title=IR Record badge=0
failed stage BP shown=1 counted+unpassed=4
hidden sizes=1024,1024 independent histories=1024 sizeof(summary)=4192 bytes for 3 arrays and histories=25165824
1000 hidden resizes ms=32.9984
```

## res_render

[res_render.cpp](res_render.cpp) · [U17](../results.md#u17)

```text
samples=100000 valid=1 submitted=1 failures=0
samples=300000 valid=1 submitted=0 failures=4
```

## route_cache

[route_cache.cpp](route_cache.cpp) · [O11](../audio-devices.md#o11)

```text
pipeBytes=108 directSamples=32
pipe=0 sound=1 identityOpens=2 decoderOpens=1 error=[]
pipe=1 sound=0 identityOpens=1 decoderOpens=0 error=[Audio source is unavailable.]
```

## route_catalog

[route_catalog.cpp](route_catalog.cpp) · [O02](../audio-devices.md#o02) · [O03](../audio-devices.md#o03) · [O10](../audio-devices.md#o10) · [O15](../audio-devices.md#o15) · [O16](../audio-devices.md#o16)

```text
added=3 list=2 default=1 opened=0
removed=1 list=2 scans=1
labelsEqual=1 selected=y
sameIdReopened=x
unusedPlayers=10 scans=10 formatChecks=480
detachedRetries=3 switches=0 newOpens=0 error=[PortAudio state query failed: fixture]
reconnectedSwitch=1 opened=1
nullEnabled=1 started=1 running=1 samples=480 callbacks=3 error=[]
```

## route_graph

[route_graph.cpp](route_graph.cpp) · [O12](../audio-devices.md#o12) · [O14](../audio-devices.md#o14)

```text
route=unknown
route=bluetooth
route=bluetooth
first=1 extraCalls=3
```

## route_intent

[route_intent.cpp](route_intent.cpp) · [O04](../audio-devices.md#o04) · [O05](../audio-devices.md#o05) · [O07](../audio-devices.md#o07) · [O08](../audio-devices.md#o08)

```text
unsupported=1 defaultActive=1
preview[unplugged]=0
preview[]=1
gain=1 rolledBack=1 opens=3 drains=1 output=[]
gain=0.8 rolledBack=1 opens=5 drains=2 output=[]
gain=0.6 rolledBack=1 opens=7 drains=3 output=[]
gain=0.4 rolledBack=0 opens=8 drains=4 output=[usb]
importId=1 enabled=000 unsupported=1
importId=0 enabled=001 unsupported=1
bufferOnly=1
scratchPlays=100 probes=400
```

## route_reopen

[route_reopen.cpp](route_reopen.cpp) · [O01](../audio-devices.md#o01) · [O09](../audio-devices.md#o09)

```text
failedStopped=1 opens=3 live=0
sameApplied=1 gameplayStart=1 opens=3 live=0
otherApplied=1 opens=4 live=1
club_us=798.083 noClub_us=0.042 kickSame=1 clapSame=1
```

## row_controls

[row_controls.cpp](row_controls.cpp) · [M04](../media.md#m04)

```text
x=180 drag=0 offset=0 button=0 row=2
x=180 drag=25 offset=25 button=0 row=0
x=180 drag=60 offset=60 button=0 row=0
x=80 drag=0 offset=0 button=1 row=0
x=80 drag=25 offset=0 button=1 row=0
x=80 drag=60 offset=0 button=0 row=0
```

## rpl_audio

[rpl_audio.cpp](rpl_audio.cpp) · [V14](../replay.md#v14) · [V16](../replay.md#v16)

```text
content_us=1000000 mixed_us=2000000 peak=0
content_us=2000000 mixed_us=2000000 peak=10101
sanitized=replay,replay
prior after cleanup=0
```

## rpl_cleanup

[rpl_cleanup.cpp](rpl_cleanup.cpp) · [V12](../replay.md#v12) · [V13](../replay.md#v13)

```text
good changed=1 pending=1
cleanup=0 failures=0 removed=1 remaining_bytes=0
cleanup=1 failures=0 removed=1 remaining_bytes=0
corrupt changed=1 pending=1
cleanup=0 failures=0 removed=1 remaining_bytes=6
cleanup=1 failures=0 removed=1 remaining_bytes=6
oversize changed=1 pending=1
cleanup=0 failures=1 removed=0 remaining_bytes=67108865
cleanup=1 failures=1 removed=0 remaining_bytes=67108865
```

## rpl_codec

[rpl_codec.cpp](rpl_codec.cpp) · [V17](../replay.md#v17)

```text
/schemaVersion=3.5 accepted=1 unchanged=1
/stageIndex=0.5 accepted=1 unchanged=1
/stageCount=1.5 accepted=1 unchanged=1
/input/0/lane=0.5 accepted=1 unchanged=1
/setup/longNoteMode=2.5 accepted=1 unchanged=1
/setup/player1/laneShufflePattern/0=2.5 accepted=0 unchanged=0 Replay lane-shuffle pattern has the wrong type
oversize wire version accepted as current=1
```

## rpl_course

[rpl_course.cpp](rpl_course.cpp) · [V03](../replay.md#v03)

```text
history12="replay/aaaaaaaaaabbbbbbbbbb_12.brd"
LN save=0 diagnostic=staging: could not insert modern replay reference found=0 reserved="replay/aaaaaaaaaabbbbbbbbbb_12.brd"
LN save=0 diagnostic=staging: could not insert modern replay reference found=0 reserved="replay/aaaaaaaaaabbbbbbbbbb_12.brd"
```

## rpl_pending

[rpl_pending.cpp](rpl_pending.cpp) · [V01](../replay.md#v01) · [V02](../replay.md#v02)

```text
directory=0 deleted=1 statements=10 removed=1 ms=0.231541
directory=1 deleted=1 statements=10 removed=1 ms=0.612584
directory=0 deleted=32 statements=134 removed=32 ms=3.09129
directory=1 deleted=32 statements=134 removed=32 ms=13.3047
directory=0 deleted=257 statements=1034 removed=257 ms=23.765
directory=1 deleted=257 statements=1034 removed=257 ms=91.8532
attempted=257 saved=255 pending=0 conflicts=2 unique=256 calls_first=2 calls_last=0 stored_pending=2
```

## rpl_practice

[rpl_practice.cpp](rpl_practice.cpp) · [V06](../replay.md#v06) · [V07](../replay.md#v07) · [V08](../replay.md#v08)

```text
last=60000000..90000000 first=60000000..90000000
last=5000000..5000000 first=5000000..5000000
43 character Korean name=0 practice preset name must contain 1 through 128 characters
attempts=1 ms=0.984083
attempts=10 ms=4.882
attempts=100 ms=45.2727
```

## rpl_recall

[rpl_recall.cpp](rpl_recall.cpp) · [V25](../replay.md#v25)

```text
retryData=0 saved flip=1 opening lane=0 recalled lane=0 flipped lane=8
```

## rpl_retry

[rpl_retry.cpp](rpl_retry.cpp) · [V23](../replay.md#v23) · [V24](../replay.md#v24) · [V26](../replay.md#v26)

```text
retry sha changed=1 mode=14->5
missing file retry chart=0 cancelled=0
preload notes=1 autoplay notes=1 different exports=23/32
```

## rpl_slots

[rpl_slots.cpp](rpl_slots.cpp) · [V09](../replay.md#v09) · [V10](../replay.md#v10)

```text
save="replay/Caaaaaaaaaa_13.brd" lookup="replay/aaaaaaaaaa_13.brd" visible=0 visible_after_CN=1
slots=100 ms=0.235792
slots=1000 ms=1.88333
slots=10000 ms=19.3721
```

## scale

[scale.cpp](scale.cpp) · [L01](../library.md#l01) · [R01](../records.md#r01)

```text
evidence 1000 hashes, one member, two reads ms 1.29775
evidence 10000 hashes, one member, two reads ms 13.3184
evidence 100000 hashes, one member, two reads ms 183.101
bar bytes 1816
folder bars 250 no-op ms 1.34933
folder bars 500 no-op ms 4.30962
folder bars 1000 no-op ms 15.3515
folder bars 2000 no-op ms 58.3258
folder bars 4000 no-op ms 223.137
```

## skin_gate

[skin_gate.cpp](skin_gate.cpp) · [K18](../skin.md#k18) · [K19](../skin.md#k19) · [K20](../skin.md#k20)

```text
rows=2 management=1
row= type=-1 selectable=0
row=Select type=5 selectable=1
music select choices=0
worker finished, rows=1 ui=Removing skin package…
route changed=1
blocked before UI poll=1
completed after UI poll=1 saved=1 ui=Skin package removed.
completed snapshots after cancel=20/20
```

## skin_lifecycle

[skin_lifecycle.cpp](skin_lifecycle.cpp) · [K11](../skin.md#k11) · [K12](../skin.md#k12) · [K13](../skin.md#k13) · [K14](../skin.md#k14) · [K15](../skin.md#k15)

```text
install selected=0 detail=0 management=0 ready=1 acquired=0 failed=- writes=0 status=Skin package installed.
declared=Z,A displayed=A,Z
select selected=1 detail=1 management=0 ready=1 acquired=1 failed=- writes=1 status=Selected skin saved.
remove selected=1 detail=1 management=0 ready=1 acquired=1 failed=- writes=1 status=Remove this skin from every profile before deleting it.
clear selected=0 detail=0 management=0 ready=1 acquired=0 failed=- writes=2 status=Gameplay skin settings saved.
collision ordinary=0 edit=0 cancel=0 install=1
replacement selected=1 detail=1 management=0 ready=1 acquired=0 failed=skin.lifecycle.activation_unavailable writes=3 status=Skin package installed.
revalidate selected=1 detail=1 management=0 ready=1 acquired=1 failed=- writes=4 status=Skin package installed.
rotate edit accepted=1 saved=0
control edit saved=84
write held=1 pending=2 actual=1 projected=2 status=Gameplay skin settings could not be saved.
rotate twice selected=1 detail=1 management=0 ready=1 acquired=1 failed=- writes=8 status=Gameplay skin settings could not be saved.
equal settings=1
history memory=1 disk=1
history memory=3 disk=1
invalid edit scan=1 count=4 active=1 valid=0 generation=4 status=Skin scan complete.
invalid edit scan=2 count=12 active=1 valid=0 generation=5 status=Skin scan complete.
invalid edit scan=3 count=28 active=1 valid=0 generation=6 status=Skin scan complete.
invalid edit scan=4 count=60 active=1 valid=0 generation=7 status=Skin scan complete.
invalid edit scan=5 count=124 active=1 valid=0 generation=8 status=Skin scan complete.
invalid edit scan=6 count=252 active=1 valid=0 generation=9 status=Skin scan complete.
invalid edit scan=7 count=252 active=1 valid=0 generation=9 status=Skin scan did not complete. Check diagnostics.
invalid edit scan=8 count=252 active=1 valid=0 generation=9 status=Skin scan did not complete. Check diagnostics.
bad import diagnostics=0 status=Skin package installed.
unselected accepted=1 pending=0
still unavailable=1
after rescan unavailable=0
mixed package management=1
remove Skin package removed. backup error=0
recovered=0 journal=1 revisions=0 skin_package_removal_recovery_incomplete
recovered=0 journal=1 revisions=0 skin_package_removal_recovery_incomplete
replaced/removed file bytes pending restart=354
offset=1 digests=3 writes=12
offset=100 digests=101 writes=111
offset=255 digests=256 writes=266
one change: offset=300 digests=256 writes=6 ready=0 status=Selected skin could not be activated.
after limit selected=1 detail=1 management=0 ready=0 acquired=0 failed=skin.lifecycle.activation_unavailable writes=272 status=Selected skin could not be activated.
restart automatic writes=4 ready checks passed=0 digests=256 retired path empty=1
```

## skin_projection

[skin_projection.cpp](skin_projection.cpp) · [K16](../skin.md#k16) · [K17](../skin.md#k17)

```text
rows=10 bytes/update=12281 median_ms=0.027583
rows=100 bytes/update=122892 median_ms=0.272375
rows=500 bytes/update=616092 median_ms=1.34208
options=32 median_ms=0.00325
options=128 median_ms=0.036791
options=256 median_ms=0.137458
```

## start_capacity

[start_capacity.cpp](start_capacity.cpp) · [Y09](../startup.md#y09)

```text
compact=0 bytes=537751552 pages=131287 freePages=131244 storedScore=150
chart=1 score=0 replay=1 music=1
AsoBMaShow could not initialize required data: Scores. The application will close to protect your data. Check available storage, storage permissions, and the app version, then try again.
profile=1 integrity=1 exit=1 fatal=1 ready=0
compact=1 bytes=176128 pages=43 freePages=0 storedScore=150
chart=1 score=1 replay=1 music=1
profile=1 integrity=1 exit=0 fatal=0 ready=1
```

## start_export

[start_export.cpp](start_export.cpp) · [Y04](../startup.md#y04) · [Y14](../startup.md#y14) · [Y15](../startup.md#y15) · [Y16](../startup.md#y16)

```text
scoreBytes=176128 preflightMedianMs=1.85758
scoreBytes=16973824 preflightMedianMs=29.0716
practiceCount=0 staged=618903 verification=618903 archive=554371 backup=0 extra=1792177 payload=553367 overhead=1004 checksums=390
practiceCount=0 exported=1
practiceCount=0 staged=618903 verification=618903 archive=554371 backup=554371 extra=2346548 payload=553367 overhead=1004 checksums=390
practiceCount=0 exported=1
practiceCount=7228 staged=5902571 verification=5902571 archive=7977527 backup=554371 extra=20337040 payload=5837035 overhead=2140492 checksums=1048450
practiceCount=7228 exported=1
practiceCount=7229 exported=0 profile export exceeds the size limit
```

## start_profiles

[start_profiles.cpp](start_profiles.cpp) · [Y01](../startup.md#y01) · [Y02](../startup.md#y02) · [Y03](../startup.md#y03) · [Y05](../startup.md#y05) · [Y06](../startup.md#y06) · [Y07](../startup.md#y07) · [Y08](../startup.md#y08) · [Y09](../startup.md#y09) · [Y10](../startup.md#y10) · [Y11](../startup.md#y11) · [Y12](../startup.md#y12)

```text
rebuilding=1 before=2
import ok=0 checks=4 scores=4 courseScores=4 opens=36 statements=1211 immediate=13 staged imported profile is invalid: profile database schema is not current
duplicate ok=0 checks=6 scores=4 courseScores=4 opens=33 statements=1037 immediate=11 profile destination is present but cannot be safely accepted: profile database schema is not current
visible=3
duplicate ok=0 checks=6 scores=4 courseScores=4 opens=33 statements=1037 immediate=11 profile destination is present but cannot be safely accepted: profile database schema is not current
visible=4
switch ok=0 checks=2 scores=0 courseScores=0 opens=17 statements=600 immediate=6 Unable to commit active profile: profile database schema is not current
targetActive=0 version=12
three pending reads ok=1 checks=0 scores=0 courseScores=0 opens=9 statements=363 immediate=3
rebuilding=0 before=4
import ok=1 checks=8 scores=4 courseScores=4 opens=40 statements=1108 immediate=12
duplicate ok=1 checks=8 scores=4 courseScores=4 opens=33 statements=921 immediate=10
visible=6
switch ok=1 checks=4 scores=0 courseScores=0 opens=14 statements=303 immediate=3
targetActive=1 version=15
three migrated reads ok=1 checks=0 scores=0 courseScores=0 opens=0 statements=57 immediate=0
reopen=0 inserted=0 ms=1082.83 database is locked
reopen=1 inserted=1 ms=2.77438
remove ok=1 checks=16 scores=0 courseScores=0 opens=32 statements=32 immediate=0
presets=1668 bytes=1048092 saved=1 bytes=1048720 usable=1 beforeRestart=0 afterRestart=1 samePlayer=0 originalDb=1 profile practice file exceeds the 1 MiB limit
size=536870912 profile=1 integrity=1 exit=1 failed=1 ready=0
size=176128 profile=1 integrity=1 exit=0 failed=0 ready=1
missingToolbar=1 status=2 language=ko daily=1 tutorial=1 revision=2
missingToolbar=0 status=2 language=system daily=0 tutorial=0 revision=0
practiceEntries=1 initializeMedianMs=5.50908
practiceEntries=100 initializeMedianMs=13.0297
practiceEntries=500 initializeMedianMs=50.2979
stale=1 swept=1 ms=0.573458
stale=100 swept=100 ms=59.1216
stale=500 swept=500 ms=301.164
```

## storageui

[storageui.cpp](storageui.cpp) · [L03](../library.md#l03) · [L04](../library.md#l04)

```text
preflight threw, measurement rows=1 known size=0 result=0 complete=0
sizeof Track=824 Row=888
groups=1000 emitted=1 model+rows ms=0.470875
groups=5000 emitted=1 model+rows ms=2.99833
groups=10000 emitted=1 model+rows ms=6.83658
```

## tool_arc

[tool_arc.py](tool_arc.py) · [N34](../native.md#n34) · [T19](../tooling.md#t19)

```text
main.dir generated ARC_DISABLED
retained-object diagnostics 3
main.dir control ARC_ENABLED
retained-object diagnostics 0
lua_skin_java_pattern_foundation_tests.dir generated ARC_DISABLED
retained-object diagnostics 3
lua_skin_java_pattern_foundation_tests.dir control ARC_ENABLED
retained-object diagnostics 0
lua_skin_foundation_http_transport_tests.dir generated ARC_DISABLED
lua_skin_foundation_http_transport_tests.dir control ARC_ENABLED
lua_skin_foundation_http_network_tests.dir generated ARC_DISABLED
lua_skin_foundation_http_network_tests.dir control ARC_ENABLED
```

## tool_args

[tool_args.py](tool_args.py) · [T01](../tooling.md#t01) · [T02](../tooling.md#t02) · [T07](../tooling.md#t07)

```text
android explicit options alone, then with the example file
0 groups=qa testers=fixture@example.invalid number=42 cli=/fixture/firebase
0 groups=internal testers= number=42 cli=firebase
android missing option value before build-only
0 build_only=0
ios explicit options alone, then with the example file
0 groups=qa testers=fixture@example.invalid number=42 cli=n/a
0 groups=internal testers= number= cli=n/a
ios missing option value before build-only
0 build_only=0
Play exported version code alone, then with the example file
0 code=123
1 Local Play uploads require an explicit, unused ANDROID_VERSION_CODE; use the Play workflow for its automatic GITHUB_RUN_NUMBER, or --build-only for a local test build.
```

## tool_assertions

[tool_assertions.py](tool_assertions.py) · [T11](../tooling.md#t11)

```text
{'native_document_tests.cpp': 9, 'archive_source_access_tests.cpp': 26, 'preview_stream_player_tests.cpp': 99, 'ios_music_stream_timeline_tests.cpp': 17, 'readme_translation_tests.cpp': 11, 'portrait_playfield_framing_tests.cpp': 7, 'presentation_orientation_state_tests.cpp': 13} assert sites: 182
-UNDEBUG start helper
void start(audio::PreviewStreamPlayer &player, const std::shared_ptr<SourceControl> &input,
           const std::shared_ptr<BackendControl> &backend) {
  std::string error;
  (__builtin_expect(!(player.Start(source(input), error)), 0) ? __assert_rtn(__func__, "preview_stream_player_tests.cpp", 153, "player.Start(source(input), error)") : (void)0);
  waitFor([&] { return backend->started.load(); });
}
pump remains: True
-DNDEBUG start helper
void start(audio::PreviewStreamPlayer &player, const std::shared_ptr<SourceControl> &input,
           const std::shared_ptr<BackendControl> &backend) {
  std::string error;
  ((void)0);
  waitFor([&] { return backend->started.load(); });
}
pump remains: True
```

## tool_identity

[tool_identity.py](tool_identity.py) · [T04](../tooling.md#t04)

```text
header=a clean=1, binary=a clean=1
header=b clean=0, binary=a clean=1
header=b clean=0, binary=b clean=0
header=b clean=0, binary=b clean=0
```

## tool_ios_audit

[tool_ios_audit.py](tool_ios_audit.py) · [T16](../tooling.md#t16) · [T17](../tooling.md#t17) · [T18](../tooling.md#t18)

```text
only the four fixture shaders 0 ['iOS artifact audit passed: <temp>/Fixture.app']
without CFBundleVersion 0 ['iOS artifact audit passed: <temp>/Fixture.app']
otool -L exits 17 0 ['iOS artifact audit passed: <temp>/Fixture.app']
```

## tool_ios_publish

[tool_ios_publish.py](tool_ios_publish.py) · [T15](../tooling.md#t15)

```text
copy no space framework missing header old
validation late error framework old header new
```

## tool_packages

[tool_packages.py](tool_packages.py) · [T09](../tooling.md#t09) · [T10](../tooling.md#t10)

```text
PASS: demo.apk contains 3 arm64-v8a libraries
PASS: demo.aab contains 3 arm64-v8a libraries
newer varying definition, compiler always fails, make.py exit 0
newer source, compiler always fails, make.py exit 1
```

## unzip_flow

[unzip_flow.cpp](unzip_flow.cpp) · [Z01](../unzip.md#z01) · [Z02](../unzip.md#z02) · [Z03](../unzip.md#z03) · [Z04](../unzip.md#z04) · [Z05](../unzip.md#z05) · [Z06](../unzip.md#z06) · [Z07](../unzip.md#z07) · [Z08](../unzip.md#z08) · [Z09](../unzip.md#z09)

```text
batch n=4 queries=4 journal rows=16
batch n=8 queries=8 journal rows=64
batch n=16 queries=16 journal rows=256
cancelled folder="retry" retried folder="retry 2" charts=16
checkpoint 1 entries (incl. marker)=18
checkpoint 2 entries (incl. marker)=18
checkpoint 3 entries (incl. marker)=0
checkpoint 4 entries (incl. marker)=0
after recovery folder="retry" reused=0 charts=32
Unzip complete 1 -> Refreshing library 0.98
Using existing unzipped folder 1 -> Refreshing library 0.98
reused=1 db changed=1
upserts=1 revision delta=1 reloads=1 modal | Unzip Complete | Unzipped archive. Library refreshed. Reused existing unzipped folder; contents not verified. Original archive kept. | 100% | Working on archive
100% before resize: track=654 fill=650 after: track=410 fill=650
100 hidden resizes, root layouts=100
moved chart: success=1 reused=1 suggested="0.bms" exists=0 indexed=1
```

## workload

[workload.cpp](workload.cpp)

```text
1000 save result=1 statements=23 vm=27457 fullScan=408 komboHistoryVm=24172 ms=4.94433
1000 player result=1001 statements=16 vm=33263 fullScan=1291 komboHistoryVm=0 ms=2.15354
1000 best result=150 statements=15 vm=18378 fullScan=1291 komboHistoryVm=0 ms=1.59017
1000 lamp result=300 statements=15 vm=17413 fullScan=1291 komboHistoryVm=0 ms=1.23012
1000 chart result=1 statements=16 vm=9295 fullScan=1291 komboHistoryVm=0 ms=1.36921
1000 recap result=1 statements=15 vm=15636 fullScan=291 komboHistoryVm=0 ms=4.30129
1000 recent result=1 statements=15 vm=221486 fullScan=1291 komboHistoryVm=0 ms=9.33725
10000 save result=1 statements=23 vm=243457 fullScan=408 komboHistoryVm=240172 ms=8.91408
10000 player result=10001 statements=16 vm=312263 fullScan=10291 komboHistoryVm=0 ms=6.18771
10000 best result=150 statements=15 vm=162378 fullScan=10291 komboHistoryVm=0 ms=5.86487
10000 lamp result=300 statements=15 vm=152413 fullScan=10291 komboHistoryVm=0 ms=5.00333
10000 chart result=1 statements=16 vm=72295 fullScan=10291 komboHistoryVm=0 ms=5.53329
10000 recap result=1 statements=15 vm=132636 fullScan=291 komboHistoryVm=0 ms=9.78696
10000 recent result=1 statements=15 vm=2192486 fullScan=10291 komboHistoryVm=0 ms=65.28
50000 save result=1 statements=23 vm=1203457 fullScan=408 komboHistoryVm=1200172 ms=33.1201
50000 player result=50001 statements=16 vm=1552263 fullScan=50291 komboHistoryVm=0 ms=29.2556
50000 best result=150 statements=15 vm=802378 fullScan=50291 komboHistoryVm=0 ms=25.6485
50000 lamp result=300 statements=15 vm=752413 fullScan=50291 komboHistoryVm=0 ms=20.914
50000 chart result=1 statements=16 vm=352295 fullScan=50291 komboHistoryVm=0 ms=26.2877
50000 recap result=1 statements=15 vm=652636 fullScan=291 komboHistoryVm=0 ms=41.5165
50000 recent result=1 statements=15 vm=10952486 fullScan=50291 komboHistoryVm=0 ms=333.548
```
