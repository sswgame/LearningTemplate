/**
 * @file ISceneSubsystem.h
 * @brief 기능 폴더가 씬(`GameObjectManager`)마다 하나씩 두는 서브시스템의 계약입니다. 레지스트리와 등록 매크로는 `SceneSubsystemRegistry.h` 이고, 서브시스템 클래스의 .cpp 가 그것을 포함해 `SW_SCENE_SUBSYSTEM` 한 줄을 둡니다.
 * @details 코어(`Object/GameObject`)는 레지스트리만 갖고 기능 서브시스템(내비게이션 …)의 타입을 모릅니다. 기능 폴더가 정적 초기화에서 이 표에 만드는 함수와
 *          돌 프레임 단계를 올리고, 매니저는 생성자에서 표를 훑어 서브시스템을 만들고 소유합니다 — 의존은 기능 → 코어 한 방향입니다.
 *          언리얼 `UWorldSubsystem`(모듈이 타입을 올리고 월드가 인스턴스를 만든다, `GetSubsystem<T>()`)과 같은 모양입니다.
 *
 *          서브시스템은 서브시스템(`Subsystem`)이고 매니저의 씬 범위(`SubsystemCollection`)가 소유한다 — 엔진 범위가 부모라 씬 범위에서 엔진 서브시스템도 찾는다.
 *          - 순서: 서브시스템이 선언한 의존(`getSubsystemDependencies`)으로 위상 정렬한 순서로 세우고(초기화), 같은 단계의 갱신도 그 순서로 돈다.
 *            매니저가 소멸하면 역순으로 내리고 지운다.
 *          - 갱신: 매니저가 등록 줄의 단계(`SceneFrameStep` 의 열거자 하나)에서 `update` 를 부릅니다(게임 스레드). 등록 줄은 `update` 가 읽고 쓰는 씬 데이터
 *            (`SceneFrameAccess`)를 반드시 적는다 — 매니저는 그 선언을 다른 서브시스템의 넘긴 일(아래)과 견주어, 일이 도는 사이에 겹치는 데이터를 고치는 갱신을 만들 때 오류로 알린다.
 *          - 프레임 일: `update` 가 워커에 넘긴 일(`SW_SCENE_SUBSYSTEM_WITH_FRAME_JOB`, `findFrameJob` 의 `FrameJob`)은 등록 줄의 마치는 단계 본문 앞에서 마칩니다.
 *            매니저가 그 단계에서 마치는 일을 모두 기다린 뒤 `completeFrameJob`(결과 쓰기)을 부르므로, 쓰기는 다른 일과 겹치지 않습니다.
 *            한 단계 안에서는 일을 넘기는 서브시스템이 먼저 돌아, 그 단계의 뒤 서비스와 사이 단계들이 일과 겹칩니다. 일이 그 사이에 읽고 쓰는 씬 데이터는 등록 줄의
 *            접근(`SceneFrameAccess`)이 말합니다. 매니저는 사이가 겹치는 두 서브시스템의 일이 겹치는 접근을 선언했거나 사이에 도는 갱신이 그 데이터를 고치면 만들 때
 *            오류로 알립니다. 겹치는 일과 고치는 갱신은 앞 단계에 둡니다.
 *            마치는 단계가 넘기는 단계 뒤가 아니면 일은 다음 프레임의 그 단계 앞에서 마치며, 그런 일은 제 사본만 읽어야 합니다(`SnapshotFrameJob`. 접근 선언이
 *            비어 있지 않으면 만들 때 오류). 객체 파괴는 그 일을 기다리지 않고, `clear` · 모듈 언로드는 기다립니다.
 *            언리얼 `FTickFunction` 의 `bRunOnAnyThread` + 끝 그룹(`EndTickGroup`) · 유니티 `JobHandle.Complete` 를 정한 자리에서 부르는 것과 같은 모양입니다.
 *          - 비우기: `GameObjectManager::clear` 가 `onSceneCleared` 를 부릅니다. 서브시스템은 남고 다음 씬에서 다시 씁니다.
 *          - 소멸: 지연 파괴가 놓은 오브젝트는 `onObjectsDestroyed` 로 받습니다(오브젝트 id 를 열쇠로 든 기록을 지우는 자리).
 *          - 얻기: `manager.getSubsystem<T>()` 입니다(씬 범위에서 타입으로 찾는다).
 *
 * @note 표는 Engine 이미지 안에서만 채웁니다. 표의 항목은 내리지 않으므로, 핫 리로드 되는 모듈(게임 · 키트)이 쓰면 언로드 뒤 죽은 함수를 가리킵니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class FrameJob;
    class GameObjectManager;
    class ISceneParticleSink;
    struct GPULight;
    struct ScenePreviewPolicy;
    struct SceneSubsystemRegistration;

    /**
     * @brief 기능이 씬 라이트 목록에 원소를 붙이는 자리입니다(`GameObjectManager::collectSubsystemLights`). 값의 순서가 목록의 순서입니다 — 상한을 넘으면 뒤에서부터 잘리므로 순서가 곧 뜻입니다.
     *        라이트 컴포넌트 → `Particles` → 프로브 볼륨 · 반사 프로브 → `ShadowOccluders` 입니다(`GPULightBuffer::collectSceneLights`).
     */
    ENUM()
    enum class SceneLightPhase : uint8
    {
        Particles,       ///< 라이트 컴포넌트 뒤 · 프로브 앞(파티클 라이트)
        ShadowOccluders, ///< 맨 뒤(2D 그림자 가림막) — 넘치면 빛보다 먼저 빠진다
    };

    /**
     * @class ISceneSubsystem
     * @brief 씬마다 하나 있는 기능 서브시스템입니다. 매니저가 만들고 소유합니다(파일 머리말 참고).
     */
    class SW_API ISceneSubsystem : public Subsystem
    {
    public:
        ~ISceneSubsystem() override = default;

        /** @brief 이번 프레임을 진행합니다(게임 스레드, 등록 줄의 단계에서). 매니저가 서브시스템 형식의 할당 태그(`kSubsystemMemoryTag`)를 걸고 부른다. */
        virtual void update( GameSeconds /*deltaTime*/ ) {}
        /**
         * @brief `update` 가 워커에 넘긴 일을 마치고 결과를 씁니다(게임 스레드, 등록 줄의 `_completeStep` 단계 본문 앞). 넘기는 일이 없는 서브시스템에는 불리지 않습니다.
         * @details 넘긴 일이 없는 프레임(빈 씬)에도 불린다 — 할 일이 없으면 바로 돌아온다. 직접 부르면 스스로 기다린다(`FrameJob::finish`).
         */
        virtual void completeFrameJob() {}
        /** @brief 넘기는 일입니다. 프레임 일 등록(`SW_SCENE_SUBSYSTEM_WITH_FRAME_JOB`)을 한 서브시스템만 냅니다. 매니저가 마치는 단계 앞과 씬을 비우기 앞에서 기다린다. */
        virtual FrameJob* findFrameJob() { return nullptr; }
        /**
         * @brief 씬을 비울 때 들고 있던 것을 놓습니다(`GameObjectManager::clear`). 서브시스템 자체는 남습니다.
         * @details 순수 가상으로 둔다. 빈 기본값이면 씬 객체 핸들 · 캐시를 든 새 서브시스템이 비우기를 잊어도 컴파일되어 앞 씬의 상태가 다음 씬으로 샌다(`EditorSubsystem::resetToFreshEditor` 와 같은 근거).
         */
        virtual void onSceneCleared() = 0;
        /**
         * @brief 지연 파괴가 오브젝트 @p listObjectID 를 놓았습니다(게임 스레드, `GameObjectManager::processDeferredDestruction` 끝 · 저장소 잠금 밖). 오브젝트 id 를 열쇠로 든 기록을 여기서 지웁니다.
         * @details 놓은 뒤라 그 id 로 찾으면 없다. 같은 id 로 다시 만든 오브젝트는 들지 않는다. 씬 비우기는 이것 대신 `onSceneCleared` 하나다.
         *          언리얼 `UWorld::AddOnActorDestroyedHandler` · Godot `SceneTree.node_removed` 자리다. 문턱마다 표를 훑어 산 것만 남기는 덜어 내기를 두지 않는다.
         */
        virtual void onObjectsDestroyed( span<const uint64> /*listObjectID*/ ) {}

        // 씬이 기능을 모르게 하는 훅 — 씬(`Scene` · `SceneSubsystem`)은 모든 서브시스템에 같은 부름을 돌리고, 기능이 자기 몫만 한다.
        /** @brief 씬 문서를 짓기 전에 그 원본 경로 @p sourcePath 를 알립니다(쿠킹본 이름을 찾는 서브시스템 — 내비메시). */
        virtual void onSceneLoading( string_view /*sourcePath*/ ) {}
        /**
         * @brief 월드 원점이 옮겨졌습니다 — 씬이 모든 루트 오브젝트를 @p delta 만큼 옮긴 뒤 부릅니다(`Scene::shiftWorldOrigin`, 게임 스레드 · 틱 밖).
         * @details 오브젝트 밖에 월드 좌표를 들고 있는 서브시스템(캐시 · 시뮬레이션 상태)이 같은 만큼 옮긴다. 오브젝트에서 매 프레임 다시 읽는 서브시스템(오디오 · 렌더 수집)은 할 일이 없다.
         */
        virtual void onWorldOriginShifted( const float3& /*delta*/ ) {}
        /**
         * @brief 모듈 @p moduleName 이 내려가기 직전입니다 — 매니저가 그 모듈 형식의 컴포넌트를 지우기 전에 부릅니다(`GameObjectManager::destroyComponentsOfModule`, 게임 스레드 · 틱 밖).
         * @details 여러 프레임에 나눠 짓던 것(셀 · 하위 레벨)은 숨긴 오브젝트와 배치가 그 형식을 들 수 있어 여기서 버리고, 다음 갱신이 새 형식으로 다시 짓는다.
         */
        virtual void onModuleUnloading( string_view /*moduleName*/ ) {}
        /** @brief 미리보기 씬의 정책을 적용합니다 — 오디오는 켜고 끄기, 물리는 고정 스텝을 읽는다. */
        virtual void applyPreviewPolicy( const ScenePreviewPolicy& /*policy*/ ) {}

        // 렌더 기여 — 렌더러(층 7)가 기능 컴포넌트를 이름으로 알지 않게 모든 서브시스템에 같은 부름을 돌린다(게임 스레드, 패킷을 채울 때 씬 · 뷰마다 한 번). 언리얼 `FSceneViewExtension` 과 같은 자리다.
        // 새 렌더 기능은 자기 폴더의 씬 서브시스템이 이것을 구현한다 — 렌더러 본문을 고치지 않는다.
        /** @brief @p phase 자리에 자기 GPU 라이트 원소를 붙입니다. */
        virtual void contributeLights( SceneLightPhase /*phase*/, vector<GPULight>& /*inoutList*/ ) const
        {
        }
        /** @brief 이번 프레임의 입자 그리기를 냅니다. */
        virtual void contributeParticles( ISceneParticleSink& /*sink*/ ) const {}
        // 씬에 하나뿐인 환경 상태(하늘 · 안개 · 표면 변형)는 여기 없다 — 환경 층의 칸 하나가 든다(`SceneEnvironmentSubsystem`, 먼저 맡은 서브시스템이 이기던 순회를 지웠다).

        static constexpr MemoryTag kSubsystemMemoryTag = MemoryTag::Scene;

    protected:
        ISceneSubsystem()                                    = default;
        ISceneSubsystem( const ISceneSubsystem& )            = delete;
        ISceneSubsystem& operator=( const ISceneSubsystem& ) = delete;
    };

    /**
     * @brief 씬(@p pManager)의 서브시스템 @p TSubsystem 입니다. 씬이 없으면 nullptr 이고, @p pManager 가 const 면 const 서브시스템입니다 — "씬 없음" 검사를 한 곳에 둔다.
     * @details 매니저 형식은 템플릿 인자로 미룬다. 이 헤더는 매니저를 앞 선언만 하므로, 본문은 `GameObjectManager` 정의를 include 한 .cpp 에서 풀린다.
     */
    template <typename TSubsystem, typename TManager>
    [[nodiscard]] auto* findSceneSubsystem( TManager* pManager )
    {
        return pManager != nullptr ? &pManager->template getSubsystem<TSubsystem>() : nullptr;
    }
} // namespace sw
