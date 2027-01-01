# 재현 프로그램의 관측값

[실행 방법과 한계](README.md) · [검토 목록](../index.md)

`62287429`의 소스와 테스트 오브젝트를 사용했다. 두 버전을 비교하는 코드는 `cec7b762`를 기준으로 한다. 실행 결과에서 임시 경로와 빌드 로그를 제외하고, 변동되는 진행 수치와 일부 진단 문구를 생략했다. 각 코드 블록은 [대조 도구](verify.py)가 출력에서 순서대로 확인하는 문자열 목록이다. 각 값은 검토 시점의 현상과 대조군을 나타낸다.

| 실행 파일 | 연결된 항목 |
| --- | --- |
| [pms_battle.py](#pms-battle) | [RG01](../records.md#rg01) · [RG05](../records.md#rg05) |
| [legacy_event.py](#legacy-event) | [RG02](../records.md#rg02) |
| [pending_recovery.py](#pending-recovery) | [RG03](../records.md#rg03) |
| [live_retry.py](#live-retry) | [RG04](../records.md#rg04) |
| [retry_audio.py](#retry-audio) | [RG04](../records.md#rg04) |
| [course_size.py](#course-size) | [RG07](../records.md#rg07) |
| [judge_replay.py](#judge-replay) | [RG09](../judgement.md#rg09) · [RG10](../judgement.md#rg10) · [RG11](../judgement.md#rg11) · [RG12](../judgement.md#rg12) · [RG13](../judgement.md#rg13) |
| [scan_resume.py](#scan-resume) | [RG14](../archives.md#rg14) · [RG15](../archives.md#rg15) · [RG17](../archives.md#rg17) · [RG18](../archives.md#rg18) · [RG26](../catalog.md#rg26) |
| [unzip_recovery.py](#unzip-recovery) | [RG16](../archives.md#rg16) · [RG19](../archives.md#rg19) |
| [catalog.py](#catalog) | [RG22](../catalog.md#rg22) · [RG23](../catalog.md#rg23) · [RG25](../catalog.md#rg25) |
| [source_viewer.py](#source-viewer) | [RG27](../catalog.md#rg27) · [RG28](../catalog.md#rg28) · [RG29](../catalog.md#rg29) · [RG30](../catalog.md#rg30) |
| [profile_recovery.py](#profile-recovery) | [RG32](../profiles.md#rg32) · [RG33](../profiles.md#rg33) · [RG34](../profiles.md#rg34) |
| [goal_awards.py](#goal-awards) | [RG36](../scores.md#rg36) · [RG41](../scores.md#rg41) |
| [ir_reconcile.py](#ir-reconcile) | [RG37](../scores.md#rg37) · [RG38](../scores.md#rg38) |
| [result_display.py](#result-display) | [RG39](../scores.md#rg39) · [RG40](../scores.md#rg40) · [RG42](../scores.md#rg42) |
| [input_hat.py](#input-hat) | [RG43](../input.md#rg43) |
| [input_winmm.py](#input-winmm) | [RG44](../input.md#rg44) |
| [input_linux.py](#input-linux) | [RG45](../input.md#rg45) · [RG48](../input.md#rg48) |
| [input_capture.py](#input-capture) | [RG46](../input.md#rg46) · [RG47](../input.md#rg47) · [RG49](../input.md#rg49) · [RG50](../input.md#rg50) |
| [skin_preferences.py](#skin-preferences) | [RG51](../interface.md#rg51) · [RG52](../interface.md#rg52) · [RG53](../interface.md#rg53) · [RG55](../interface.md#rg55) |
| [ui_display.py](#ui-display) | [RG56](../interface.md#rg56) |
| [ui_nested.py](#ui-nested) | [RG57](../interface.md#rg57) |
| [ui_ir.py](#ui-ir) | [RG58](../interface.md#rg58) |
| [ui_links.py](#ui-links) | [RG59](../interface.md#rg59) |
| [media_transport.py](#media-transport) | [RG60](../media.md#rg60) · [RG61](../media.md#rg61) · [RG68](../media.md#rg68) |
| [media_queue.py](#media-queue) | [RG62](../media.md#rg62) · [RG63](../media.md#rg63) · [RG70](../media.md#rg70) |
| [media_publish.py](#media-publish) | [RG64](../media.md#rg64) · [RG65](../media.md#rg65) · [RG66](../media.md#rg66) |
| [media_route.py](#media-route) | [RG67](../media.md#rg67) · [RG71](../media.md#rg71) |
| [saf_pause.py](#saf-pause) | [RG74](../mobile.md#rg74) |

<a id="pms-battle"></a>
## [pms_battle.py](pms_battle.py)

```text
pms_path original=9 retryPolicy=0
pms_path ruleset=5 stored=9 parsed=9 watch=1 detail=1 prior=1
pms_buffered original=10 retryPolicy=0
pms_buffered ruleset=5 stored=10 parsed=9 watch=0 detail=0 prior=1
```

<a id="legacy-event"></a>
## [legacy_event.py](legacy_event.py)

```text
base migration
orphan=0 pass=1 ok=1 version=21 score=1234
orphan=0 pass=2 ok=1 version=21 score=1234
orphan=1 pass=1 ok=1 version=21 score=1234
orphan=1 pass=2 ok=1 version=21 score=1234
head migration
orphan=0 pass=1 ok=1 version=21 score=1234
orphan=0 pass=2 ok=1 version=21 score=1234
orphan=1 pass=1 ok=0 version=2 score=1234
orphan=1 pass=2 ok=0 version=2 score=1234
```

<a id="pending-recovery"></a>
## [pending_recovery.py](pending_recovery.py)

```text
invalid=0 opened=1 attempted=3 saved=3
invalid=1 opened=1 attempted=0 saved=0
```

<a id="live-retry"></a>
## [live_retry.py](live_retry.py)

```text
base durable=0 failNext=0 mediaLoads=0 launched=1
base durable=0 failNext=1 mediaLoads=0 launched=1
base durable=1 failNext=0 mediaLoads=0 launched=1
base durable=1 failNext=1 mediaLoads=0 launched=1
head durable=0 failNext=0 mediaLoads=0 launched=1
head durable=0 failNext=1 mediaLoads=0 launched=1
head durable=1 failNext=0 mediaLoads=1 launched=1
head durable=1 failNext=1 mediaLoads=1 launched=0
```

<a id="retry-audio"></a>
## [retry_audio.py](retry_audio.py)

```text
reload=0 missing=0 ready=1 playable=1
reload=0 missing=1 ready=1 playable=1
reload=1 missing=0 ready=1 playable=1
reload=1 missing=1 ready=1 playable=0
```

<a id="course-size"></a>
## [course_size.py](course_size.py)

```text
plain=7316 timed=7727 budget=7521 plainRoundTrip=1 timedEncoded=0 Replay JSON exceeds the configured limit
```

<a id="judge-replay"></a>
## [judge_replay.py](judge_replay.py)

```text
case commands baseline
LR2 START variant=0 raw=4 eventsEqual=1 norm=4 gauges=72 lamp=0 updates=1200000,1501000,1550000,1600000,7001000, inputOnly=72/0 matched=1
LR2 START variant=1 raw=6 eventsEqual=1 norm=4 gauges=72 lamp=0 updates=1200000,1500500,1501000,1550000,1600000,7001000, inputOnly=72/0 matched=1
LR2 START variant=2 raw=6 eventsEqual=1 norm=4 gauges=72 lamp=0 updates=1200000,1300000,1450000,1500500,1501000,1550000,7001000, inputOnly=72/0 matched=1
LR2 START variant=3 raw=4 eventsEqual=1 norm=4 gauges=90 lamp=800 updates=1200000,1500500,1501000,1550000,1600000,7001000, inputOnly=72/0 matched=0
LR2 SELECT variant=2 raw=6 eventsEqual=1 norm=4 gauges=72 lamp=0 updates=1200000,1300000,1450000,1500500,1501000,1550000,7001000, inputOnly=72/0 matched=1
Beatoraja START variant=2 raw=6 eventsEqual=1 norm=4 gauges=90 lamp=800 updates= inputOnly=90/800 matched=1
case commands current
LR2 START variant=0 raw=4 eventsEqual=1 norm=4 gauges=72 lamp=0 updates=1200000,1501000,1550000,1600000,7001000, v5=72/0 matched=1  inputOnly=72/0 matched=1
LR2 START variant=1 raw=6 eventsEqual=1 norm=4 gauges=72 lamp=0 updates=1200000,1500500,1501000,1550000,1600000,7001000, v5=90/300 matched=0
LR2 START variant=2 raw=6 eventsEqual=1 norm=4 gauges=72 lamp=0 updates=1200000,1300000,1450000,1500500,1501000,1550000,7001000, v5=90/300 matched=0
LR2 START variant=3 raw=4 eventsEqual=1 norm=4 gauges=90 lamp=800 updates=1200000,1500500,1501000,1550000,1600000,7001000, identical_to_variant1=1 v5=90/800 matched=1  inputOnly=72/0 matched=0
LR2 SELECT variant=2 raw=6 eventsEqual=1 norm=4 gauges=72 lamp=0 updates=1200000,1300000,1450000,1500500,1501000,1550000,7001000, v5=90/300 matched=0
Beatoraja START variant=2 raw=6 eventsEqual=1 norm=4 gauges=90 lamp=800 updates= v5=90/800 matched=1  inputOnly=90/800 matched=1
case late baseline
delay 300000 offset 10000
Beatoraja late=0 PG=1 poor=1 EX=2 eventsEqual=1 inputOnly=0 matched=0
Beatoraja late=1 PG=0 poor=2 EX=0 eventsEqual=1 inputOnly=0 matched=0
delay 2000 offset 209000
Beatoraja late=0 PG=0 poor=1 EX=0 eventsEqual=1 inputOnly=0 matched=0
Beatoraja late=1 PG=0 poor=2 EX=0 eventsEqual=1 inputOnly=0 matched=1
case late current
delay 300000 offset 10000
Beatoraja late=0 PG=1 poor=1 EX=2 eventsEqual=1 v5=2 matched=1  inputOnly=0 matched=0
Beatoraja late=1 PG=0 poor=2 EX=0 eventsEqual=1 v5same=1 v5=2 matched=0
delay 2000 offset 209000
Beatoraja late=0 PG=0 poor=1 EX=0 eventsEqual=1 v5=0 matched=1  inputOnly=0 matched=0
Beatoraja late=1 PG=0 poor=2 EX=0 eventsEqual=1 v5same=1 v5=0 matched=0
case handoff baseline
x=1 lane=0 total=2 totalLN=2 totalBS=0 eager=0 tail=1 PG=1 stillHolding=0
x=8 lane=7 total=2 totalLN=0 totalBS=2 eager=0 tail=1 PG=1 stillHolding=0
case handoff current
x=1 lane=0 total=2 totalLN=2 totalBS=0 eager=0 tail=1 PG=1 stillHolding=0
x=1 lane=0 total=2 totalLN=2 totalBS=0 eager=1 tail=1 PG=1 stillHolding=0
x=8 lane=7 total=2 totalLN=0 totalBS=2 eager=0 tail=0 PG=0 stillHolding=1
x=8 lane=7 total=2 totalLN=0 totalBS=2 eager=1 tail=1 PG=1 stillHolding=0
case bmson current
Beatoraja t3=0 originalMode=0 summaryMode=3 count=2 holds=0 old=100/800 summary=100/800 rankAvailable=0 MAXfilter=0 FAILEDfilter=0 export=100/800 live=100/800 EX=4
Beatoraja t3=1 originalMode=1 summaryMode=1 count=2 holds=2 old=72/800 summary=72/0 rankAvailable=1 MAXfilter=0 FAILEDfilter=1 export=100/800 live=100/800 EX=4
LR2 t3=0 originalMode=0 summaryMode=3 count=2 holds=0 old=100/800 summary=100/800 rankAvailable=0 MAXfilter=0 FAILEDfilter=0 export=100/800 live=100/800 EX=4
LR2 t3=1 originalMode=1 summaryMode=1 count=2 holds=2 old=52.064/800 summary=52.064/0 rankAvailable=1 MAXfilter=0 FAILEDfilter=1 export=84.128/800 live=84.128/800 EX=4
case cadence current
Beatoraja step=100us time=1000100..1200200 old=100/800 export=100/800 live=100/800 EX=4
Beatoraja step=1000us time=1000100..1200200 old=100/800 export=100/800 live=100/800 EX=4
Beatoraja step=1500us time=1000100..1200200 old=100/800 export=100/800 live=100/800 EX=4
Beatoraja step=2000us time=1000100..1200200 old=100/800 export=100/800 live=100/800 EX=4
LR2 step=100us time=1000100..1200200 old=72.9056/0 export=86.132/800 live=86.132/800 EX=4
LR2 step=1000us time=1000100..1200200 old=72.9056/0 export=86.132/800 live=72.9056/0 EX=4
LR2 step=1500us time=1000100..1200200 old=72.9056/0 export=86.132/800 live=86.132/800 EX=4
LR2 step=2000us time=1000100..1200200 old=72.9056/0 export=86.132/800 live=72.9056/0 EX=4
case projection current
cases=7140 full_vs_constant=0 cursor_vs_from_start=0
case dense current
Beatoraja abort=0 rate=50 raw=4084 eventsEqual=1 v5=2 matched=1  inputOnly=2 matched=1
Beatoraja abort=0 rate=100 raw=4084 eventsEqual=1 v5=2 matched=1  inputOnly=2 matched=1
Beatoraja abort=0 rate=150 raw=4084 eventsEqual=1 v5=2 matched=1  inputOnly=2 matched=1
Beatoraja abort=0 rate=200 raw=4084 eventsEqual=1 v5=2 matched=1  inputOnly=2 matched=1
Beatoraja abort=1 rate=50 raw=4084 eventsEqual=1 v5=2 matched=1  inputOnly=2 matched=1
Beatoraja abort=1 rate=100 raw=4084 eventsEqual=1 v5=2 matched=1  inputOnly=2 matched=1
Beatoraja abort=1 rate=150 raw=4084 eventsEqual=1 v5=2 matched=1  inputOnly=2 matched=1
Beatoraja abort=1 rate=200 raw=4084 eventsEqual=1 v5=2 matched=1  inputOnly=2 matched=1
LR2 abort=0 rate=50 raw=4084 eventsEqual=1 v5=2 matched=1  inputOnly=2 matched=1
LR2 abort=0 rate=100 raw=4084 eventsEqual=1 v5=2 matched=1  inputOnly=2 matched=1
LR2 abort=0 rate=150 raw=4084 eventsEqual=1 v5=2 matched=1  inputOnly=2 matched=1
LR2 abort=0 rate=200 raw=4084 eventsEqual=1 v5=2 matched=1  inputOnly=2 matched=1
LR2 abort=1 rate=50 raw=4084 eventsEqual=1 v5=2 matched=1  inputOnly=2 matched=1
LR2 abort=1 rate=100 raw=4084 eventsEqual=1 v5=2 matched=1  inputOnly=2 matched=1
LR2 abort=1 rate=150 raw=4084 eventsEqual=1 v5=2 matched=1  inputOnly=2 matched=1
LR2 abort=1 rate=200 raw=4084 eventsEqual=1 v5=2 matched=1  inputOnly=2 matched=1
```

<a id="scan-resume"></a>
## [scan_resume.py](scan_resume.py)

```text
bom mixed=0 afterRefresh=0 afterRebuild=0 expected=1
bom mixed=1 afterRefresh=1 afterRebuild=2 expected=2
late read held=1 first batch=1
completed=1 committed=1 count=16
late read after restore count=32
empty=0 step=before count=1 cache=1 Old
empty=0 step=rebuild count=2 cache=1 New Old
empty=0 step=refresh count=2 cache=1 New Old
empty=0 step=forced count=2 cache=1 New Old
empty=1 step=before count=0 cache=0
empty=1 step=rebuild count=0 cache=0
empty=1 step=refresh count=0 cache=0
empty=1 step=forced count=1 cache=1 New
upgrade=0 stop=0 step=finish count=105 sub=-1 cache=105
upgrade=0 stop=0 step=refresh count=105 sub=-1 cache=105
upgrade=0 stop=1 step=finish count=105 sub=-1 cache=105
upgrade=0 stop=1 step=refresh count=105 sub=-1 cache=105
upgrade=1 stop=0 step=finish count=105 sub=-1 cache=105
upgrade=1 stop=0 step=refresh count=105 sub=-1 cache=105
upgrade=1 stop=1 step=first count=100 sub=100 cache=-1
upgrade=1 stop=1 step=second count=0 sub=100 cache=-1
upgrade=1 stop=1 step=finish count=5 sub=-1 cache=5
upgrade=1 stop=1 step=refresh count=5 sub=-1 cache=5
upgrade=1 stop=1 step=rebuild count=105 sub=-1 cache=105
```

<a id="unzip-recovery"></a>
## [unzip_recovery.py](unzip_recovery.py)

```text
temporary=0 pass=1 completed=1 pending=0 kept=0
temporary=0 pass=2 completed=1 pending=0 kept=0
temporary=1 pass=1 completed=0 pending=1 kept=1
temporary=1 pass=2 completed=0 pending=1 kept=1
stem=238 reuse=0 extracted=1
stem=238 reuse=1 extracted=1
stem=239 reuse=0 extracted=1
stem=239 reuse=1 extracted=0
```

<a id="catalog"></a>
## [catalog.py](catalog.py)

```text
pair '' old=1 new=1
pair md5 old=1 new=1
pair '-' old=1 new=0
pair '0' old=1 new=0
pair lower(hex(zeroblob(16))) old=1 new=0
move pass=1 rows=2 preferredOld=1 tableOld=1
move pass=2 rows=2 preferredOld=1 tableOld=1
removed pending=1
after full refresh pending=0
```

<a id="source-viewer"></a>
## [source_viewer.py](source_viewer.py)

```text
branch=1 legacy=0 notes=1 bpm=120/120/120 revised=0
branch=1 legacy=1 notes=1 bpm=120/120/120 revised=0
branch=2 legacy=0 notes=2 bpm=120/120/120 revised=1
branch=2 legacy=1 notes=2 bpm=0/0/120 revised=0
tag=0 random=1 options=1 before=1 after=1
tag=1 random=1 options=0 before=1 after=0
tag=1 random=1 options=0 before=1 after=0
scale=0.0000015 start=2000001 old=02,03, new=03,
scale=0.000001 start=2000001 old=02,03, new=
scale=0.002 start=2002000 old=02,03, new=02,03,
bars=4 notes=6 beats=3 bpm=120 prep=1500000 practice=1500000
bars=5 notes=3 beats=3 bpm=120 prep=1500000 practice=1500000
bars=5 notes=6 beats=6 bpm=120 prep=3000000 practice=3000000
```

<a id="profile-recovery"></a>
## [profile_recovery.py](profile_recovery.py)

```text
damaged=0 ok=1 reused=1 sourceRows=1 copyRows=0
freshRows=1
damaged=1 ok=0 reused=0 missing profile component: replays.db
locked=33
released=33
nextScan=45
```

<a id="goal-awards"></a>
## [goal_awards.py](goal_awards.py)

```text
prior projector
pending=0 source=table before=0 after=1 award=10
pending=0 source=level before=0 after=1 award=10
pending=0 source=folder before=0 after=1 award=10
pending=1 source=table before=0 after=1 award=10
pending=1 source=level before=0 after=1 award=10
pending=1 source=folder before=0 after=1 award=10
oldWelcome=0 newWelcome=1 applies=21002 newWelcomeAfterSave=1 days=1 configs=2
current projector
pending=0 source=table before=0 after=1 award=10
pending=0 source=level before=0 after=1 award=10
pending=0 source=folder before=0 after=1 award=10
pending=1 source=table before=0 after=0 award=0
pending=1 source=level before=0 after=0 award=0
pending=1 source=folder before=0 after=1 award=10
oldWelcome=0 newWelcome=1 applies=21002 newWelcomeAfterSave=1 days=1 configs=2
```

<a id="ir-reconcile"></a>
## [ir_reconcile.py](ir_reconcile.py)

```text
receipt conflict score=90 kept=1 upserted=0 removed=0 ambiguous=0
projected=1 remote=1 receipt=1 sentWhenDue=0
projected=0 remote=1 receipt=0 sentWhenDue=1
```

<a id="result-display"></a>
## [result_display.py](result_display.py)

```text
job=malformed_response requiresAuth=1
job=ambiguous_partial_import requiresAuth=1
job=missing_api_key requiresAuth=1
summary before=1 queued, 1 failed afterEmpty=1
old graph
markers=40 vertexBytes=13440 indexBytes=4800
current graph
markers=50000 vertexBytes=16800000 indexBytes=6000000
```

<a id="input-hat"></a>
## [input_hat.py](input_hat.py)

```text
cec7b762
ordinary fresh=0 initial=[retry+ ] physical=[R- ] logical=[]
ordinary fresh=1 initial=[retry+ ] physical=[R- ] logical=[]
realtime fresh=0 initial=[retry+ ] physical=[R- ] logical=[]
realtime fresh=1 initial=[retry+ ] physical=[R- ] logical=[]
62287429
ordinary fresh=0 initial=[retry+ ] physical=[R- ] logical=[]
ordinary fresh=1 initial=[retry+ ] physical=[R- ] logical=[retry+ ]
realtime fresh=0 initial=[retry+ ] physical=[R- ] logical=[]
realtime fresh=1 initial=[retry+ ] physical=[R- ] logical=[retry+ ]
```

<a id="input-winmm"></a>
## [input_winmm.py](input_winmm.py)

```text
resolver cec7b762
old pair saved, old 1->2 settled ids=A:1 A:2 edges=0+ 0- 1+ 1-
old pair saved, new 1->2 settled ids=A A:2 edges=1+ 1-
old pair saved, new 2 at launch  ids=A:1 A:2 edges=0+ 0- 1+ 1-
saved after new 1->2, same run   ids=A A:2 edges=0+ 0- 1+ 1-
saved after new 1->2, relaunch   ids=A:1 A:2 edges=1+ 1-
old single, new 1->2 (intended) ids=A A:2 edges=0+ 0-
resolver 62287429
old pair saved, old 1->2 settled ids=A:1 A:2 edges=0+ 0- 1+ 1-
old pair saved, new 1->2 settled ids=A A:2 edges=1+ 1-
old pair saved, new 2 at launch  ids=A:1 A:2 edges=0+ 0- 1+ 1-
saved after new 1->2, same run   ids=A A:2 edges=0+ 0- 1+ 1-
saved after new 1->2, relaunch   ids=A:1 A:2 edges=1+ 1-
old single, new 1->2 (intended) ids=A A:2 edges=0+ 0-
```

<a id="input-linux"></a>
## [input_linux.py](input_linux.py)

```text
cec7b762
both fds ready S=[1000+ 10000- 11000+ 20000- ]
other fd ready after poll S=[1000+ 10000- 11000+ 20000- ]
focus restored, post-claim timeout S=[513000+ 520000- ]
focus restored, no post-claim timeout S=[503000+ 520000- ]
62287429
both fds ready S=[1000+ 10000- 11000+ 20000- ]
other fd ready after poll S=[1000+ 20000- ]
focus restored, post-claim timeout S=[513000+ 520000- ]
focus restored, no post-claim timeout S=[]
```

<a id="input-capture"></a>
## [input_capture.py](input_capture.py)

```text
cec7b762
resize draft=[] saves=0 dead/activation/release=0.05/0.65/0.3
resize draft=[0] saves=0 dead/activation/release=0.05/0.65/0.3
resize draft=[0.65] saves=0 dead/activation/release=0.05/0.65/0.3
resize draft=[0.55] saves=0 dead/activation/release=0.05/0.65/0.3
changeTab=0 after 0.8 -> 0.79 saves=0 listening=1 after neutral -> 0.8 saves=1
changeTab=1 after 0.8 -> 0.79 saves=0 listening=1 after neutral -> 0.8 saves=1
gyro UI actions modeled, remaining=0 demand=0 started=1 stopped=1
62287429
resize draft=[] saves=1 dead/activation/release=0/0.2/0.1
resize draft=[0] saves=1 dead/activation/release=0/0.2/0.1
resize draft=[0.65] saves=0 dead/activation/release=0.05/0.65/0.3
resize draft=[0.55] saves=1 dead/activation/release=0.05/0.55/0.3
changeTab=0 after 0.8 -> 0.79 saves=0 listening=1 after neutral -> 0.8 saves=1
changeTab=1 after 0.8 -> 0.79 saves=1 listening=0 after neutral -> 0.8 saves=1
gyro UI actions modeled, remaining=1 demand=1 started=1 stopped=0
v2 mode=4 wrong=1 hidden=1 correct=2
v2 mode=6 wrong=2 hidden=1 correct=3
v2 mode=8 wrong=8 hidden=0 correct=0
v12 mode=4 wrong=0 hidden=0 correct=4
v12 mode=6 wrong=0 hidden=0 correct=6
v12 mode=8 wrong=0 hidden=0 correct=8
```

<a id="skin-preferences"></a>
## [skin_preferences.py](skin_preferences.py)

```text
-- Random --
scan generation=1 entries=1
direct selectable=1 [red][Random]
direct selectable=1 [Random][red][Random]
scan generation=0 entries=1
-- profile isolation --
scan generation=1 entries=1
prepare Day=1
direct selectable=1
direct selectable=0 skin_lr2_include_cycle
scan generation=2 entries=1
prepare Day=0 skin_lr2_include_cycle skin_activation_entry_invalid
scan generation=3 entries=1
prepare Day=1
same live tree with both scan generation=4 entries=1
prepare Day=0 skin_lr2_include_cycle skin_activation_entry_invalid
-- revision preferences --
install A=1
install B=1
committed=1 edit=0 mode=920
install A=1
committed=1 edit=0 mode=921
committed=1 edit=1 mode=920
restart committed=1 edit=0 mode=921
-- pinning --
pinned=0 digest_matches=1 runtime=red
pinned=1 digest_matches=1 runtime=red.bmp
```

<a id="ui-display"></a>
## [ui_display.py](ui_display.py)

```text
cec7b762 status=3 writes=0 preview=0 saved=1/1920x1080 cap=0
62287429 status=0 writes=1 preview=0 saved=0/1280x720 cap=60
```

<a id="ui-nested"></a>
## [ui_nested.py](ui_nested.py)

```text
cec7b762 button dy=25 inner=0 outer=25
button dy=50 inner=0 outer=50
blank dy=25 inner=25 outer=25
blank dy=50 inner=25 outer=50
62287429 button dy=25 inner=25 outer=25
button dy=50 inner=25 outer=50
blank dy=25 inner=25 outer=25
blank dy=50 inner=25 outer=50
```

<a id="ui-ir"></a>
## [ui_ir.py](ui_ir.py)

```text
cec7b762
change=0 focus=0 origin=draft key=typed
change=0 focus=1 origin=draft key=typed
change=0 focus=2 origin=draft key=typed
change=1 focus=0 origin=draft key=typed
change=1 focus=1 origin=draft key=typed
change=1 focus=2 origin=draft key=typed
62287429
change=0 focus=0 origin=draft key=typed
change=0 focus=1 origin=draft key=typed
change=0 focus=2 origin=draft key=typed
change=1 focus=0 origin=saved key=empty
change=1 focus=1 origin=draft key=empty
change=1 focus=2 origin=saved key=typed
```

<a id="ui-links"></a>
## [ui_links.py](ui_links.py)

```text
cec7b762 제작자:https://example.invalid/song links=1 protected=1
作者:www.example.invalid links=1 protected=1
제작자: https://example.invalid/song links=1 protected=1
custom:https://example.invalid/song links=1 protected=1
mailto:www.example.invalid links=1 protected=1
62287429 제작자:https://example.invalid/song links=0 protected=0
作者:www.example.invalid links=0 protected=0
제작자: https://example.invalid/song links=1 protected=1
custom:https://example.invalid/song links=0 protected=0
mailto:www.example.invalid links=0 protected=0
```

<a id="media-transport"></a>
## [media_transport.py](media_transport.py)

```text
cec7b762
end-of-queue: native.loaded=1 resume=1 playing=1 status=
preparation failure after EOF: handoff=0 native.loaded=1 playing=0
handoff: native=B retainedLoadedTrack=- resume=1 playing=1
62287429
end-of-queue: native.loaded=1 resume=0 playing=0 status=No music track is loaded.
preparation failure after EOF: handoff=1 native.loaded=1 playing=0
handoff: native=B retainedLoadedTrack=A resume=1 playing=1
```

<a id="media-queue"></a>
## [media_queue.py](media_queue.py)

```text
cec7b762
named then now playing: order=ABCD loaded=A cursor=0 detachedNext=-1 next=B
remove preparing C: order=ABD loaded=C cursor=-1 detachedNext=2 next=D
one rejected rewrite, append: ok=1 ui=AC persisted=AC
62287429
named then now playing: order=ABCD loaded=A cursor=-1 detachedNext=2 next=C
remove preparing C: order=ABD loaded=C cursor=0 detachedNext=-1 next=B
one rejected rewrite, append: ok=1 ui=AC persisted=ABC
```

<a id="media-publish"></a>
## [media_publish.py](media_publish.py)

```text
different uid test: root survives=1 result=0
non-Apple desktop branch, no hard links: png=0
movie, no hard links + size cap: result=0
after cleanup: out/C.mp4 exists=1 bytes=1024 of 4096
```

<a id="media-route"></a>
## [media_route.py](media_route.py)

```text
cec7b762
shared=0 preview before=0 preview after default swap=0
reapply default 48k, B rejects all opens: attempts= live=0 status=Applied
62287429
shared=0 preview before=0 preview after default swap=1
reapply default 48k, B rejects all opens: attempts=BB live=-1 status=FailedStopped
```

<a id="saf-pause"></a>
## [saf_pause.py](saf_pause.py)

```text
state=1 permitted=true requests=1
state=0 permitted=false requests=1
state=-1 permitted=false requests=0
```
