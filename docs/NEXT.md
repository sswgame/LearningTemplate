# 할 일

할 일 · 계획만 둔다. 한 줄은 "무엇을 한다" 하나다. 끝난 줄은 지우고(기록은 git), 까닭 · 배경 · 끝난 일 설명은 커밋 본문에 쓴다. 규칙 · 결정은 `docs/agents/`, 절차는 스킬(`ponytail` 결함 고치기 · `preflight` · `linux-verify` · `scenario-debug`)에 둔다.

## 00. 진행 중인 물결







## 0. 1 ms 측정(큰 것부터, 전후 값을 적는다)

  - `GT.Scene.serviceJob.SceneNavigationSubsystem` 3.2 ms · 그 안의 `GT.Navigation.waitCrowd` 2.8 ms(`nav_crowd`)
  - `GT.Editor.publishDrawSnapshot` 2.5 ms · `GT.Editor.step.panels` 1.1 ms(`panels8000`)
  - `GT.Physics.moveCharacters` 2.3 ms(`character_move`, 개수 비례, 감시)
  - `GT.Animation.evaluate` 1.8 ms(`townsfolk`) · 1.4 ms(`appearance_churn` 50 명)
  - `RT.Packet.submitGraph` 1.4 ~ 1.7 ms(안쪽 스코프로 나눠 본다)
  - `RT.PrepareHook`: 지난 값 1.9 ms. 이번 load 보고에는 없어 어느 실행에서 도는지부터 본다(에디터 실행)
  - `CharacterAppearanceComponent` 틱: 지난 값 6.7 ms CPU 합(400 명)을 같은 조건으로 다시 잰다

## 1. 통합 빌드에서 할 일(메인 폴더)

시나리오는 `App -scenario=<Content 기준 경로> -unattended -scenario-keep-going`(`engine/automation/editor/` 는 `-EnableEditor`)로 돌리고, 아래 짧은 이름은 `game/testbed/automation/<이름>.scenario.xml` 이다.


## 4. 리플레이


## 7. Linux


## 8. 플랫폼 · 실기기


## 사용자에게 받을 것

