/**
 * @file SceneFrameStep.h
 * @brief 씬 한 프레임의 단계 열거입니다. 열거자 순서가 실행 순서입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @brief 씬 한 프레임(`GameObjectManager::update`)의 단계입니다. 이름은 `EnumNameCache::getEnumName` 으로 읽습니다.
     * @details 열거자 순서가 실행 순서입니다. 프레임 순서를 설명하는 곳은 이 열거형 하나이고, 다른 주석(`TickGroup` · `ScenePhysicsSubsystem` · 매니저)은 이 열거형을 가리킵니다.
     *          등록 검사(`SceneSubsystemList::validateJobs`)가 단계를 `<` 로 견주므로 순서를 바꾸면 뜻이 바뀝니다.
     *          - 단계 본문은 매니저의 `runFrameStep( step, deltaTime )` 의 switch 칸 하나입니다(본문 없는 단계도 칸이 있어 열거자를 더하면 -Wswitch 가 칸을 요구한다).
     *            프로파일 스코프(`GT.Scene.tick.*`)는 본문이 듭니다.
     *          - 모든 단계 본문 앞에서 그 단계에 마치기로 한 씬 서브시스템의 프레임 일(`SW_SCENE_SUBSYSTEM`)을 마칩니다(모두 기다린 뒤 `completeFrameJob` 이 결과를 쓴다).
     *          - 모든 단계 끝에 매니저가 그 단계에 등록한 씬 서브시스템(`SW_SCENE_SUBSYSTEM( Type, 단계, 접근 )`)의 `update` 를 부릅니다. 본문은 서비스를 부르지 않으므로
     *            어느 단계에 등록해도 돈다. 한 단계 안에서는 프레임 일을 넘기는 서비스가 먼저 돈다(일이 같은 단계의 뒤 서비스와 겹친다).
     *          - 언리얼 `UWorld::Tick` 이 `RunTickGroup( TG_PrePhysics … TG_PostUpdateJob )` 사이에 물리 · 내비게이션 · 애니메이션을 끼우는 것과 같은 자리이고,
     *            유니티 `PlayerLoop` 처럼 단계 목록으로 적습니다. 끼워 넣는 것은 열거자 하나 · switch 칸 하나입니다.
     *          - 컴포넌트 틱 그룹은 물리 앞 둘(PrePhysics · DuringPhysics)과 물리 뒤 둘(PostPhysics · PostUpdate)로 나뉩니다. 그래서 PostPhysics 이후의 틱은
     *            이번 프레임의 바디 자세 · 겹침을 보고, 앞의 두 그룹은 지난 프레임의 것을 봅니다. 앞 그룹에서 쓴 애니메이터 파라미터 · 트랜스폼은 같은 프레임의
     *            애니메이션 · 물리에 들고, PostPhysics 이후에 쓴 것은 다음 프레임에 듭니다.
     *          - 오브젝트가 없으면 컴포넌트 틱 단계만 건너뜁니다. 적용 · 병합 · 파괴는 늘 돌아서 빈 씬에 넣은 `deferPostTick` 도 돈다.
     *          - 메시 LOD · 텍스처 스트리밍은 `FlushEnd` 에서 사본을 워커에 넘기고 다음 프레임의 `FlushEnd` 본문 앞에서 마칩니다.
     *          - 그리는 게임의 마지막 3D 고정 스텝은 `Physics` 에서 준비만 하고 `DestroyPost` 뒤에 워커로 넘겨 다음 프레임의 `MainThreadTasks` 본문 앞에서 마칩니다(`ScenePhysicsSubsystem` 의
     *            "미루는 스텝"). 그 프레임의 PostPhysics 이후 틱과 그림이 보는 자세는 한 스텝 앞이고, 다음 프레임의 틱이 보는 상태는 미루지 않은 것과 같습니다.
     */
    ENUM()
    enum class SceneFrameStep : uint8
    {
        MainThreadTasks,    ///< 엔진의 메인 스레드 작업(`TaskSubsystem::dispatchMainThreadTasks`)
        Destroy,            ///< 지난 프레임 뒤에 지운 오브젝트 · 컴포넌트를 놓는다
        Merge,              ///< 틱 밖에서 만든 오브젝트를 목록에 합친다
        BeginPlay,          ///< 플레이 중에 붙은 컴포넌트를 틱 전에 시작한다. onBeginPlay 가 구조를 바꾸면 이번 틱에 든다
        AssetArrival,       ///< 로드가 끝난 에셋을 기다리던 프리미티브에 넘긴다(`PrimitiveRegistry::updateAssetWaiters`). 틱이 이번 프레임에 도착한 메시를 본다
        FrameSystems,       ///< 붙은 프레임 시스템(`ISceneFrameSystem`)을 붙인 순서의 파도로 돌린다(`SceneFrameSystemList::ParallelPlan`). 접근이 겹치지 않는 병렬 시스템(`ISceneParallelFrameSystem`)은
                            ///< 같은 파도에서 `TaskSubsystem` 워커로 병렬로 돈다. 조종 시스템이 모든 폰의 이번 틱 의도를 채운다. 붙인 순서의 뜻은 읽기 · 쓰기 선언(`SceneFrameAccess`)이 말하고 어긋나게 붙이면 거절한다
        TickPrePhysics,     ///< PrePhysics · DuringPhysics 그룹 병렬 틱(`SceneTickScheduler::tickPhase`, 구조 동결)
        ApplyPrePhysics,    ///< 틱이 남긴 것을 적용한다. 구조 변경 → 틱 중 트랜스폼 쓰기 → 틱 뒤 큐 → 병합 → 시작(`StructuralChangeBuffer::flush`)
        Navigation,         ///< 비동기 경로 질의를 수확하고 타일을 바꾼 뒤, 틱이 건 목적지를 군중에 넣고 군중 진행 · 경로 질의를 워커로 넘긴다(애니메이션과 겹친다)
        Animation,          ///< 포즈 · 스킨 팔레트 · 루트 모션. 물리 앞이라 키네마틱 히트박스가 이번 포즈를 쫓는다
        FlushPostAnimation, ///< 본문 앞에서 군중 결과(자리 · 컨트롤러 속도)를 쓰고(`completeFrameJob`) 더티 트랜스폼을 월드로 펼친다. 그 속도 · 자리가 이번 물리에 든다
        Physics,            ///< 겹침 월드(2D 콜라이더) → 강체(고정 스텝 · 움직인 바디 일괄 읽기 · 보간 자세 일괄 쓰기)(`ScenePhysicsSubsystem`). 접촉 · 겹침 이벤트는 모으기만 한다
        FlushPostPhysics,   ///< 물리가 쓴 자리를 월드로 펼친 뒤 모은 접촉 · 겹침 이벤트를 나눠 준다(`ScenePhysicsEventsSubsystem`). 아래 틱과 이번 그림이 그 자리와 처리 결과를 본다
        SpatialIndex,       ///< 공간 색인(`SceneSpatialGridSubsystem`)이 움직인 항목을 모아 뒤 버퍼 일을 넘긴다. 접촉 처리까지 끝난 자리를 보고, 일은 아래 틱과 겹쳐 돌며 그 틱은 앞 버퍼를 읽는다
        TickPostPhysics,    ///< PostPhysics · PostUpdate 그룹 병렬 틱. 이번 프레임의 바디 자세 · 겹침을 본다
        ApplyPostPhysics,   ///< 위 그룹이 남긴 것을 적용(`StructuralChangeBuffer::flush`)
        FlushEnd,           ///< 그리기 전에 더티 트랜스폼을 펼친다. 뒤이어 메시 LOD · 텍스처 스트리밍 서비스가 펼친 자리로 고른다
        DestroyPost,        ///< 이 프레임에 지운 것(맞은 투사체 등)을 놓는다
        Count,
    };
} // namespace sw
