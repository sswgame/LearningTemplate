/**
 * @file InteractableComponent.h
 * @brief 상호작용할 수 있는 오브젝트입니다. 상호작용 종류(데이터), 맞춤 지점, 쿨다운, 강조 요청 플래그를 담습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/SlotHandle.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Rendering/Renderer/Interface/InstanceHighlight.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/ITimeCatchUp.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractionView.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct SpatialGridLayerDesc;

    /** @brief 상호작용을 시작할 수 없는 까닭입니다(디버거가 판정 결과를 사유별로 보인다). 거리 · 각 · 시야는 고르는 쪽(`InteractionView`)이 따로 본다. */
    ENUM()
    enum class InteractionBlockReason : uint8
    {
        None = 0,           ///< 시작할 수 있다
        NoDefinition,       ///< 정의가 테이블에 없다
        Disabled,           ///< 꺼져 있다
        Cooldown,           ///< 쿨다운 중이다
        MissingRequiredTag, ///< 하는 쪽이 필수 태그를 갖지 않았다
        ForbiddenTag,       ///< 하는 쪽이 금지 태그(기절 등)를 가졌다
    };

    /** @brief 강조를 요청한 원천입니다. 원천마다 비트 하나라 한쪽이 끄는 것이 다른 쪽의 요청을 지우지 않습니다. */
    ENUM()
    enum class InteractionHighlightSource : uint8
    {
        Focus = 1, ///< 고른 대상(`InteractorComponent`)
        Sense = 2, ///< 단서 감각(`ClueSenseComponent`)
    };

    /**
     * @class InteractableComponent
     * @brief 종류(`_interactionID`)는 상호작용 테이블(`_catalogPath`)에서 찾습니다. 코드로 정의를 넣으면(`setDefinition`) 그 정의가 우선합니다.
     * @details 맞춤 지점(`tryComputeAlignmentPoint`)은 하는 쪽이 설 위치와 방향이다. 정의의 마커 이름(`_alignmentMarker`)을 이 오브젝트의 소켓과 마커 테이블
     *          (`SocketSetComponent` 의 `*.sockets.xml`, 마커의 +Z 가 하는 쪽이 볼 방향)에서 찾고, 없으면 오브젝트의 원점과 앞 방향을 쓴다. 하는 쪽이 시작할 때
     *          그 위치를 마커 이름의 워프 목표로 넣으면(`MotionWarpingComponent`), 애니메이션이 모션 워핑으로 손을 문고리에 맞춘다.
     *          강조 요청은 고른 하는 쪽(`InteractorComponent`)이 켜고 끄는 원자 플래그이므로 렌더러와 UI 가 아무 때나 읽을 수 있다(`getHighlightRequest`).
     *          완료(`completeInteraction`)는 쿨다운을 걸고, 완료 수를 늘리고(같은 오브젝트의 기믹 트리거가 읽어 가며, 상호작용은 장치를 모른다),
     *          `InteractionCompletedEvent` 를 내고, 권한 훅에 알린다. 게임 스레드에서 부르며, 하는 쪽이 호출을 틱 뒤로 미룬다.
     */
    REFLECT( Category = "Interaction", DisplayName = "Interactable", Tooltip = "Something an interactor can use: data-defined type, alignment point, cooldown, highlight" )
    class SW_GAME_API InteractableComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( InteractableComponent );

        explicit InteractableComponent( GameObject& owner );
        ~InteractableComponent() override = default;

        /** @brief 격자를 맞추기 시작하는 하는 쪽 수입니다. 하나는 목록을 한 번 도는 것이 격자를 맞추는 것과 비용이 같다. */
        static constexpr uint32 kMinInteractorCountForGrid = 2;
        /** @brief 대상이 공간(3D · 2D)마다 올리는 씬 공간 색인 층입니다(`SceneSpatialGridSubsystem`). 헤더가 서술자 형식을 몰라도 되게 .cpp 에 정의한다. */
        static const SpatialGridLayerDesc& getSpatialLayer( InteractionSpace space );

        void onPostLoad() override;
        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        void onPropertyChanged( PropertyName propertyName ) override;
        /** @brief 스트리밍으로 내려가 있던 세계 시간만큼 쿨다운을 한 번에 흘립니다(`_bCooldownCatchUp` 일 때). */
        void catchUpTime( GameSeconds away );

        /** @brief 정의를 코드로 넣습니다. 테이블보다 우선합니다. */
        void setDefinition( const InteractionDef& def );
        /** @brief 현재 정의입니다. 테이블에 없으면 nullptr 입니다. */
        const InteractionDef* getDefinition() const;
        /** @brief 쥔 정의의 사거리(m)입니다. 정의가 없으면 값이 없다(사거리 0 과 가른다). */
        FUNCTION( Watch = "Interaction.HeldMaxDistance", Tooltip = "Max distance (m) of the interaction definition the interactable on target holds" )
        optional<float32> findHeldMaxDistance() const;
        /** @brief 현재 정의를 테이블째 쥐는 포인터입니다(세션이 쥔다 — 테이블을 다시 읽어도 진행 중인 세션은 옛 정의를 끝까지 읽는다). 코드로 넣은 정의는 이 컴포넌트가 가진다. */
        shared_ptr<const InteractionDef> shareDefinition() const;
        /** @brief 켜져 있고, 쿨다운이 끝났고, @p interactor 의 태그가 조건을 만족하면 true 입니다(`findBlockReason` 이 `None`). */
        bool isAvailableFor( const GameObject& interactor ) const { return findBlockReason( interactor ) == InteractionBlockReason::None; }
        /** @brief @p interactor 가 지금 이것을 시작할 수 없는 첫 까닭입니다(정의 · 꺼짐 · 쿨다운 · 필수 태그 · 금지 태그 순). 시작할 수 있으면 `None` — 상호작용 디버거가 보인다. */
        InteractionBlockReason findBlockReason( const GameObject& interactor ) const;
        /**
         * @brief 하는 쪽이 설 월드 위치와 방향입니다. 방향은 요이며 라디안이고, `atan2( 앞.x, 앞.z )` 로 구합니다.
         * @return 정의의 마커를 소켓 테이블에서 찾았으면 true 입니다. 못 찾았으면 false 이고, 오브젝트의 원점과 앞 방향을 씁니다.
         */
        bool tryComputeAlignmentPoint( float3& outPosition, float32& outYaw ) const;

        void setInteractionID( const hashed_string& id );
        /** @brief 상호작용 테이블 경로를 바꾸고 정의를 다시 찾습니다. 필수 필드입니다. 비어 있으면 정의를 찾지 않고 오류로 알립니다. */
        void  setCatalogPath( string_view path );
        void  setEnabled( bool bEnabled ) { _bEnabled = bEnabled; }
        bool  isEnabled() const { return _bEnabled; }
        int32 getPriority() const { return _priority; }
        FUNCTION( Watch = "Interaction.CooldownRemaining", Tooltip = "Seconds left before the interactable on target can be used again" )
        float32 getCooldownRemaining() const { return _cooldownLeft.getRemaining(); }

        /** @brief @p source 의 강조를 요청하거나 취소합니다. 원천 하나라도 요청하면 강조합니다. 아무 스레드에서 불러도 됩니다. */
        void setHighlightRequested( InteractionHighlightSource source, bool bRequested )
        {
            const uint8 bit = static_cast<uint8>( source );
            if ( bRequested )
                _highlightSources.fetch_or( bit, std::memory_order_relaxed );
            else
                _highlightSources.fetch_and( static_cast<uint8>( ~bit ), std::memory_order_relaxed );
        }
        /** @brief 요청이 있으면 정의의 강조 방식이고, 없으면 None 입니다. 렌더러와 UI 가 읽습니다. */
        InstanceHighlightStyle getHighlightRequest() const;

        /** @brief 상호작용이 끝났을 때 부릅니다. 쿨다운, 완료 수, 이벤트, 권한 훅을 처리합니다. 게임 스레드에서 부릅니다. */
        void completeInteraction( const GameObject& interactor );
        /**
         * @brief @p listener 의 멤버 함수 @p Method( const GameObject& 끝낸 쪽 ) 를 같은 오브젝트의 상호작용 완료에 겁니다. 돌려받은 구독을 @p listener 의 멤버로 듭니다.
         * @details 상자 · 줍기 · 채집 · 밀기 · 숨기가 듣는다 — 상호작용은 그것들을 모른다. 게임 스레드(틱 뒤)에서 온다. 켜지지 않았거나 파괴 대기 중인 컴포넌트에는 부르지 않는다
         *          (`GameObjectEvents::listen` 과 같은 규칙). 시작(`onBeginPlay`)에서 부른다. 상호작용이 없으면 빈 구독이다.
         */
        template <auto Method, typename TComponent>
        [[nodiscard]] static Subscription registerCompleted( TComponent& listener )
        {
            static_assert( std::is_base_of_v<Component, TComponent>, "the listener must be a component" );
            InteractableComponent* const pInteractable = findOnOwner( listener );
            if ( pInteractable == nullptr )
                return Subscription{};
            TComponent* const pListener = &listener;
            return pInteractable->_completed.add( [pListener]( const GameObject& user )
            {
                const bool bCannotReceive = pListener->isPendingDestroy() || pListener->isActiveSelf() == false;
                if ( bCannotReceive )
                    return;
                std::invoke( Method, pListener, user );
            } );
        }
        /** @brief 지금까지 끝난 횟수입니다. 아무 스레드에서 읽어도 됩니다. 기믹 트리거가 지난번에 읽은 수와 비교해서 사용 횟수로 셉니다. */
        uint32 getCompletedCount() const { return _completedCount.load( std::memory_order_relaxed ); }
        /** @brief 마지막으로 끝낸 쪽입니다. 밀기 방향과 채집 보상 대상을 정하는 데 씁니다. */
        GameObjectHandle getLastInteractor() const { return _lastInteractor; }

    protected:
        /**
         * @brief 씬의 상호작용 대상 목록(`ComponentRegistry`)과 공간 색인(공간마다 항목 하나, 반 크기 = 최대 도달 거리)에 등록합니다.
         *        하는 쪽이 씬 전체를 순회하지 않고 이 목록 · 격자에서 고릅니다.
         */
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        /** @brief @p component 와 같은 오브젝트의 상호작용입니다. 없으면 nullptr 입니다. */
        static InteractableComponent* findOnOwner( const Component& component );
        /** @brief 정의를 다시 찾고(`loadDefinition`) 공간 색인 항목의 반 크기를 맞춥니다. */
        void resolveDefinition();
        void loadDefinition();
        /** @brief 공간 색인 항목의 반 크기를 지금 정의의 최대 도달 거리로 맞춥니다. 틱 안이면 틱 뒤로 미룬다(색인은 게임 스레드에서만 고친다). */
        void    syncSpatialExtent();
        float32 getSpatialExtent() const;
        /**
         * @brief 강조 요청을 이 오브젝트의 메시에 옮깁니다(`MeshComponent::setHighlight` → 강조 패스). 바뀐 때만 씁니다. 자기 틱에서 부릅니다(자기 오브젝트라 워커에서 써도 된다).
         * @details 결정: 요청 플래그는 고른 쪽(`InteractorComponent`)이 다른 오브젝트의 틱에서 켠다. 메시를 거기서 바로 고치면 남의 오브젝트를 쓰는 것이라,
         *          대상 자신이 다음 틱에 읽어 옮긴다(한 프레임 늦다).
         */
        void applyHighlightToMeshes();

    private:
        PROPERTY( Category = "Interaction", DisplayName = "Interaction", Tooltip = "Interaction type id in the catalog" )
        CatalogKey<InteractionDef> _interactionID{};
        PROPERTY( Category = "Interaction", DisplayName = "Catalog", Tooltip = "Interaction table (required)" )
        AssetRef<InteractionCatalog> _catalogPath;
        PROPERTY( Category = "Interaction", DisplayName = "Last Interactor", Tooltip = "Who completed it last (runtime)" )
        GameObjectHandle _lastInteractor{};
        PROPERTY( RuntimeState, Category = "Interaction", DisplayName = "Cooldown Left", Tooltip = "Time left before it can be used again", Units = s )
        Countdown _cooldownLeft{};
        PROPERTY( Category = "Interaction", DisplayName = "Priority", Tooltip = "Higher wins over nearer candidates" )
        int32 _priority{ 0 };
        PROPERTY( Category = "Interaction", DisplayName = "Enabled" )
        uint8 _bEnabled : 1;
        PROPERTY( Category = "Interaction", DisplayName = "Cooldown Catch Up", Tooltip = "The cooldown keeps running while the object is streamed out (applied when it comes back)" )
        uint8 _bCooldownCatchUp : 1;
        PROPERTY( Interface = ITimeCatchUp )
        TimeCatchUpPort<InteractableComponent> _catchUpPort{ *this };

        shared_ptr<const InteractionDef> _pDef; ///< 코드로 넣은 정의이거나, 공유 테이블을 함께 쥐는 별칭 포인터(테이블의 정의)
        PROPERTY( Transient )
        AssetReloadWatch<InteractionCatalog> _catalogReload; ///< 정의를 찾았을 때의 `SharedAssetCache<InteractionCatalog>::getReloadCount` 값. 달라지면 다시 찾는다
        PROPERTY( Transient )
        InstanceHighlight _appliedHighlight; ///< 메시에 마지막으로 옮긴 강조(강조가 있는 동안은 나중에 붙은 메시에도 다시 옮긴다)
        PROPERTY( Transient )
        optional<uint64>                             _completedUpdateCount{}; ///< 마지막으로 끝낸 프레임(`GameObjectManager::getUpdateCount`). 같은 프레임의 두 번째 완료를 거절한다
        MulticastDelegate<void( const GameObject& )> _completed;              ///< 끝남 알림(`registerCompleted`)
        PROPERTY( Transient )
        atomic<uint32> _completedCount; ///< 끝난 횟수. 같은 오브젝트의 기믹 트리거가 읽어 간다
        PROPERTY( Transient )
        atomic<uint8> _highlightSources; ///< `InteractionHighlightSource` 비트
        PROPERTY( Transient )
        uint8 _bHasOverride;
        PROPERTY( Transient )
        SlotHandle _arrSpatialEntry[2]; ///< 공간(3D · 2D)마다의 색인 항목(등록 ~ 해제)
    };
} // namespace sw
