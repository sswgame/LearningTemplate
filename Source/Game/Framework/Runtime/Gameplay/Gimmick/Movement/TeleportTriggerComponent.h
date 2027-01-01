/**
 * @file TeleportTriggerComponent.h
 * @brief 들어온 것을 다른 자리로 순간이동시키는 볼륨입니다(텔레포터 · 포털 · 층 이동 문).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Component/SceneTeleportCursor.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class SceneLinkComponent;

    struct WorldTransitionDef;

    /** @brief 링크 볼륨 안에 들어와 경계를 아직 넘지 않은 몸 하나입니다. */
    REFLECT()
    struct LinkApproach
    {
        REFLECT_BODY();

        PROPERTY()
        GameObjectHandle _object{};
        PROPERTY()
        float3 _previousPosition{}; ///< 지난번에 본 자리(월드 원점과 무관한 절대 자리)
        /** @brief 지난번 뒤 순간이동한 몸은 그 사이를 지나온 것이 아니라 경계를 넘은 것으로 세지 않는다. */
        SceneTeleportCursor _teleportCursor{};
    };

    /**
     * @class TeleportTriggerComponent
     * @brief 활성자가 들어오면(`TriggerComponent` — 겹침 또는 거리) `_destination` 오브젝트의 자리로 옮기고 운동을 지웁니다(`TeleportType::ResetPhysics`).
     * @details 판정은 서버다(옮기기는 게임 상태다) — 예측하는 클라이언트는 서버의 자리로 바로잡힌다(언리얼 텔레포터가 `HasAuthority` 뒤에서 `TeleportTo` 를 부르는 자리).
     *          `_bMatchFacing` 이면 몸 요와 조종 요를 도착 오브젝트의 앞(+Z)에 맞춘다. 도착 오브젝트가 다른 텔레포트 볼륨이면(짝 포털) 그 볼륨은 도착한 것이 나갈 때까지 그것의 진입을 세지 않는다 —
     *          나갔다 다시 들어와야 돌아간다. 도착 자리가 그 볼륨 밖이면(겹침이 생기지 않으면) 물리가 한 걸음 돈 뒤 기다림을 버린다. 안에 선 채 저장 · 복원해도 되돌아가지 않는다. 동작의 순간이동은 `object.teleport`(`ObjectActions`)이다.
     *
     *          같은 오브젝트에 `SceneLinkComponent` 가 있으면 링크 모드다. 들어온 순간이 아니라 링크 경계를 넘을 때 링크의 출구로 옮기며 운동량을 잇는다(`GameObjectManager::traverseLink`).
     *          `_destination` 은 비워 두고 `_bMatchFacing` 은 보지 않는다(링크가 돌린다). 겹침 볼륨은 경계 앞으로 한 프레임에 가는 거리보다 넉넉히 나와 있어야 한다.
     *
     *          다른 월드로 가는 포탈은 전환 id(`_transition`, `*.worlds.xml` 의 `<Transition>`)만 적는다 — 도착할 곳 · 연출 · 조건은 그 줄이 든다. 링크가 함께 있으면 `<Seamless>` 전환이고,
     *          시작할 때 그 줄이 링크의 너머를 채운다(`WorldSubsystem::connectSeamlessLink`). 링크가 없으면 화면을 덮고 옮긴다(`WorldSubsystem::requestTransition`).
     */
    REFLECT( TickMode = Main, Category = "Gimmick", DisplayName = "Teleport Trigger", Tooltip = "Moves what enters to the destination object (portal, floor door); with a Scene Link it moves what crosses the boundary" )
    class SW_GAME_API TeleportTriggerComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( TeleportTriggerComponent );

        explicit TeleportTriggerComponent( GameObject& owner );
        ~TeleportTriggerComponent() override = default;

        /** @brief 도착 오브젝트를 정합니다. 코드로 만든 볼륨 · 테스트가 씁니다. 씬에 놓은 볼륨은 PROPERTY 가 채웁니다. */
        void setDestination( GameObjectHandle destination ) { _destination = destination; }
        /** @brief 쓸 전환을 정합니다(`setDestination` 과 같은 쓰임). */
        void setTransition( const CatalogKey<WorldTransitionDef>& transition ) { _transition = transition; }
        /** @brief 월드를 옮겨 온 @p arrived 가 이 포탈 안에 서 있을 수 있다 — 나갈 때까지 그것의 진입을 세지 않아 바로 되돌아가지 않는다. 전환 포탈이 아니거나 버튼으로 드나들면 할 일이 없다. */
        void expectTransitionArrival( GameObjectHandle arrived );
        /** @brief 도착 오브젝트(링크 모드면 링크의 출구, 전환 포탈이면 전환)가 없거나 둘을 함께 적었으면 오류를 남깁니다. 되살아난 도착(안에 선 채 저장)을 다시 기다립니다. */
        void onBeginPlay() override;
        /** @brief 도착했는데 겹침이 생기지 않은 것과 거리로 재어 나간 것을 도착에서 빼고, 링크 모드면 경계를 넘은 것을 옮깁니다. */
        void onTick( TickContext& context ) override;
        void onPropertyChanged( PropertyName propertyName ) override;

    protected:
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;
        /** @brief 링크 모드면 지금 자리부터 경계를 지켜보고, 아니면 바로 발동합니다. */
        void onBodyEntered( const GameObject& other ) override;
        /** @brief 나간 몸은 도착과 지켜보기에서 뺀다(다음 진입은 센다). */
        void onBodyExited( const GameObject& other ) override;
        /** @brief 꺼지면 안의 것을 내보낸 것이다(트리거 계약) — 도착과 지켜보기를 잊습니다. */
        void onOwnerActiveInHierarchyChanged() override;

    private:
        /** @brief @p arrived 가 이 볼륨에 도착했다 — 나갈 때까지 그것의 진입을 세지 않는다. 꺼진 볼륨이면 아무것도 하지 않는다. */
        void expectArrival( GameObjectHandle arrived );
        /** @brief @p object 가 나갔다 — 다음 진입은 센다. */
        void removeArrival( GameObjectHandle object );
        /** @brief 지켜보는 몸 가운데 이번에 경계를 넘은 것을 `_listCrossed` 에 모아 틱 뒤에 발동시킵니다. */
        void updateLinkCrossing( TickContext& context, const SceneLinkComponent& link );
        /** @brief `_enterButton` 을 누른 안의 몸을 `_listCrossed` 에 모아 틱 뒤에 발동시킵니다. */
        void updateButtonEntry( TickContext& context );
        /** @brief `_listCrossed` 를 틱 뒤에 발동시킵니다. */
        void deferCrossed( TickContext& context );
        /** @brief 넘은 것을 발동시킵니다(틱 뒤 — 남의 오브젝트를 옮긴다). */
        void activateCrossed( GameObjectManager& manager );
        /** @brief 전환 포탈을 시작합니다 — 링크가 있으면 그 너머를 전환이 가리키는 월드로 채웁니다. 전환과 @p pLink 가 맞지 않으면 오류를 남긴다. */
        void beginTransitionPortal( SceneLinkComponent* pLink ) const;

    private:
        /** @brief 겹침이 아직 생기지 않은 도착 하나입니다. */
        struct PendingArrival
        {
            GameObjectHandle _object{};
            optional<uint64> _step{}; ///< 도착 뒤 첫 틱의 물리 스텝 번호 — 이보다 돌았는데 진입이 없으면 도착 자리가 볼륨 밖이다
        };

        PROPERTY( Category = "Teleport", DisplayName = "Destination", Tooltip = "Object whose position (and +Z facing) the activator is moved to; leave empty with a Scene Link" )
        GameObjectHandle _destination{};
        PROPERTY( Category = "Teleport", DisplayName = "Transition", Tooltip = "World transition (<Transition> of *.worlds.xml) used instead of Destination; with a Scene Link it must be a <Seamless> one" )
        CatalogKey<WorldTransitionDef> _transition{};
        PROPERTY( Category = "Teleport", DisplayName = "Match Facing", Tooltip = "Turn the body and the control rotation to the destination's forward" )
        uint8 _bMatchFacing : 1;
        PROPERTY( Category = "Teleport", DisplayName = "Enter Button", Tooltip = "Intent button pressed inside to go through (a pipe); empty teleports on entry" )
        hashed_string _enterButton{};
        PROPERTY( RuntimeState, Category = "Teleport", DisplayName = "Arrivals", Tooltip = "Objects that arrived here and have not left yet; their entry is ignored (runtime)" )
        vector<GameObjectHandle> _listArrival{};
        PROPERTY( RuntimeState, Category = "Teleport", DisplayName = "Link Approaches", Tooltip = "Bodies inside that have not crossed the link boundary yet (runtime)" )
        vector<LinkApproach> _listApproach{};

        PROPERTY( NoSave )
        vector<PendingArrival> _listPendingArrival; ///< `_listArrival` 가운데 겹침을 아직 기다리는 것
        PROPERTY( NoSave )
        vector<GameObjectHandle> _listCrossed; ///< 이번 틱에 경계를 넘은 것
    };
} // namespace sw
