/**
 * @file PoseAfterimageSubsystem.cpp
 * @brief 씬 하나의 잔상 컴포넌트(`PoseAfterimageComponent`) 프레임 일입니다 — 쌓인 시간만큼 사본을 늙히고 끄며 간격마다 포즈를 고정한다.
 * @details 사본은 다른 오브젝트라 쓰기는 틱 밖 게임 스레드 일이다. 컴포넌트마다 매 틱 큐로 미루면 미룬 일이 인스턴스 수만큼 쌓이고 순서가 워커 순서가 된다.
 *          그래서 컴포넌트는 틱에서 시간만 쌓고(`PostUpdate` 그룹), 이 서비스가 `ApplyPostPhysics`(틱 뒤 큐를 비운 직후, 그리기 앞 트랜스폼 펼치기 앞)에서 켜진 컴포넌트를 등록 순서로 한 번에 돈다.
 *          예전 큐 일과 같은 프레임의 같은 자리라 이번 프레임의 포즈를 고정하고, 프레임 시스템(`ApplyPrePhysics`, 포즈 앞)으로 옮기면 한 프레임 묵은 포즈를 찍는다.
 *          언리얼 `UWorldSubsystem` 이 등록받은 목록을 돌고, Mass 처리기가 한 종류를 한 번에 도는 자리다.
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Animation/Component/PoseAfterimageComponent.h"
#include "Engine/World/Object/GameObject/ComponentHandle.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

namespace sw
{
    /**
     * @class PoseAfterimageSubsystem
     * @brief 씬마다 하나 있는 잔상 컴포넌트의 프레임 일입니다(파일 머리말 참고).
     */
    class PoseAfterimageSubsystem final : public ISceneSubsystem
    {
    public:
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::derived(); ///< 키에 싣지 않는다: 컴포넌트가 자기 상태를 들고, 이것은 등록 목록뿐이다.
        /** @brief 이 서비스의 등록 줄입니다(`SW_SCENE_SUBSYSTEM` 가 정의한다). */
        static const SceneSubsystemRegistration& getSceneSubsystemRegistration();
        SW_SUBSYSTEM_NAME( "PoseAfterimageSubsystem", MemoryTag::Animation );

        explicit PoseAfterimageSubsystem( GameObjectManager& manager );

        PoseAfterimageSubsystem( const PoseAfterimageSubsystem& )            = delete;
        PoseAfterimageSubsystem& operator=( const PoseAfterimageSubsystem& ) = delete;

        /** @brief 켜진 잔상 컴포넌트마다 쌓인 시간을 적용합니다(`PoseAfterimageComponent::advanceGhosts`, 등록 순서). */
        void update( GameSeconds deltaTime ) override;
        /** @brief 들고 있는 것이 없다 — 컴포넌트가 자기 상태를 든다. */
        void onSceneCleared() override {}

    private:
        GameObjectManager*      _pManager;
        vector<ComponentHandle> _listHandleScratch; ///< 도는 동안의 핸들 사본(재사용 버퍼)
    };

    // 사본이 새로 켜지고 포즈가 고정되며(구조 · 자리 쓰기) 읽는 것은 원본 포즈뿐이다. 워커에 넘기는 일이 없어 다른 서비스의 프레임 일과 겹치지 않는다.
    SW_SCENE_SUBSYSTEM( PoseAfterimageSubsystem, ApplyPostPhysics, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{ SceneDataType::Structure, SceneDataType::Transform }, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{} ) )

    PoseAfterimageSubsystem::PoseAfterimageSubsystem( GameObjectManager& manager )
        : _pManager{ &manager }
        , _listHandleScratch{}
    {
    }

    void PoseAfterimageSubsystem::update( GameSeconds /*deltaTime*/ )
    {
        // 시간은 컴포넌트 틱이 쌓은 것을 쓴다 — 틱이 돌지 않은(편집 모드 · 꺼진) 컴포넌트는 바뀌지 않는다.
        GameObjectManager& manager = *_pManager;
        manager.forEachActiveRegistered<PoseAfterimageComponent>( _listHandleScratch, [&manager]( PoseAfterimageComponent& afterimage )
        { afterimage.advanceGhosts( manager ); } );
    }
} // namespace sw
