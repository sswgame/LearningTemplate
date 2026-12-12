/**
 * @file SurfaceComponentSubsystem.cpp
 * @brief 씬 하나의 표면 컴포넌트 프레임 일입니다 — 발 아래 표면 읽기(`GroundSurfaceComponent`), 표면 변형 도장(`SurfaceStampComponent`).
 * @details 두 컴포넌트는 예전에 매 틱 자기 일을 통째로 틱 뒤 큐로 미뤘다(물리 질의 · 씬 서브시스템 쓰기는 게임 스레드 일이다) — 컴포넌트 수만큼 미룬 일이 쌓이고 순서는 워커 순서였다.
 *          이제 컴포넌트는 칸과 등록(`ComponentRegistry`)만 들고, 이 서비스가 같은 자리(`ApplyPrePhysics` — PrePhysics 틱이 남긴 것을 적용한 뒤, 물리 앞)에서 타입마다 등록 순서로 한 번에 돈다.
 *          발 아래 읽기가 먼저다 — 이동 계수가 이번 물리에 든다. 언리얼 `UWorldSubsystem` 이 등록받은 목록을 돌고, Mass 처리기가 한 종류를 한 번에 도는 자리다.
 *          씬 서브시스템(`ISceneSubsystem`)이고 `SW_SCENE_SUBSYSTEM` 줄로 매니저마다 하나 생긴다(`manager.getSubsystem<sw::SurfaceComponentSubsystem>()`).
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Environment/Surface/GroundSurfaceComponent.h"
#include "Engine/Environment/Surface/SurfaceStampComponent.h"
#include "Engine/Object/GameObject/GameObjectManager.inl"
#include "Engine/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

#include "Foundation/Object/ComponentHandle.h"

namespace sw
{
    /**
     * @class SurfaceComponentSubsystem
     * @brief 씬마다 하나 있는 표면 컴포넌트의 프레임 일입니다(파일 머리말 참고).
     */
    class SurfaceComponentSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived(); ///< 키에 싣지 않는다: 컴포넌트가 자기 상태를 들고, 이것은 등록 목록뿐이다.
        /** @brief 이 서비스의 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        static constexpr const utf8*             kSubsystemName = "SurfaceComponentSubsystem";
        const utf8*                              getSubsystemName() const override { return kSubsystemName; }

        explicit SurfaceComponentSubsystem( GameObjectManager& manager );

        SurfaceComponentSubsystem( const SurfaceComponentSubsystem& )            = delete;
        SurfaceComponentSubsystem& operator=( const SurfaceComponentSubsystem& ) = delete;

        /** @brief 켜진 표면 컴포넌트를 타입마다 등록 순서로 돕니다 — 발 아래 읽기 → 도장 → 지면 머티리얼. */
        void update( GameSeconds deltaTime ) override;
        /** @brief 들고 있는 것이 없다 — 컴포넌트가 자기 상태를 든다. */
        void onSceneCleared() override {}

    private:
        GameObjectManager*      _pManager;
        vector<ComponentHandle> _listHandleScratch; ///< 타입 하나를 도는 동안의 핸들 사본(재사용 버퍼)
    };

    // 예전 틱 뒤 큐와 같은 자리다 — PrePhysics 틱이 남긴 것을 적용한 뒤(구조 변경 · 트랜스폼 쓰기 · 틱 뒤 큐), 물리 앞.
    SW_SCENE_SUBSYSTEM( SurfaceComponentSubsystem, ApplyPrePhysics, SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure, SceneDataKind::Transform } ) )

    SurfaceComponentSubsystem::SurfaceComponentSubsystem( GameObjectManager& manager )
        : _pManager{ &manager }
        , _listHandleScratch{}
    {
    }

    void SurfaceComponentSubsystem::update( GameSeconds deltaTime )
    {
        (void)deltaTime;
        GameObjectManager& manager = *_pManager;
        // 발 아래 읽기가 먼저다 — 이동 계수가 이번 물리에 들고, 지역 접촉이 먼저 읽었으면 다시 읽지 않는다(`sampleGroundOnce`).
        manager.forEachActiveRegistered<GroundSurfaceComponent>( _listHandleScratch, [&manager]( GroundSurfaceComponent& ground )
        { ground.finishFrameSample( manager ); } );
        manager.forEachActiveRegistered<SurfaceStampComponent>( _listHandleScratch, [&manager]( SurfaceStampComponent& stamp )
        { stamp.applyStamp( manager ); } );
    }
} // namespace sw
