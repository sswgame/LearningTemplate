#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Time/Countdown.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"
#include "Engine/World/Character/Socket/SocketSetComponent.h"
#include "Engine/World/Environment/Surface/SurfaceSample.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCueItemDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Interface/IAbilityCueSink.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        constexpr string_view kQualityAxis = "quality"; ///< 품질 등급 축. 값(low · medium …)은 데이터(`AssetTags`)가 정한다
    } // namespace

    /**
     * @class AbilityCuePlayerComponent
     * @brief 씬 하나에서 나고 있는 큐 항목을 모두 쥐고, 지연을 기다렸다 내고, 끝난 것 · 멈춘 것을 정리합니다. 임시 오브젝트 하나에 하나만 붙습니다.
     * @details 상태는 목록 하나다. 던지고 잊는 항목은 목록에 들지 않고 끝난 항목은 그 프레임에 빠지므로, 나는 큐가 없으면 틱은 목록이 빈 것만 보고 돌아간다.
     *          씬 서브시스템이 아니라 컴포넌트인 까닭: 게임 모듈을 다시 읽을 때 씬의 컴포넌트는 `onEndPlay` 를 지나 내려가지만, 엔진 씬이 쥔 서브시스템은 내린 모듈의 가상 함수 표를 가리킨 채 남는다.
     */
    REFLECT( NotPlaceable, Category = "Framework", DisplayName = "Ability Cue Player", Tooltip = "Holds the gameplay cue items playing in this scene" )
    class AbilityCuePlayerComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( AbilityCuePlayerComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 움직임이 끝난 자리에 붙은 항목을 옮긴다

        explicit AbilityCuePlayerComponent( GameObject& owner );
        ~AbilityCuePlayerComponent() override;

        /** @brief 씬의 재생기입니다. 없으면 세웁니다. 게임 스레드에서 부릅니다. */
        static AbilityCuePlayerComponent* getOrCreate( GameObjectManager& manager );
        /** @brief 씬의 재생기입니다. 큐를 낸 적이 없으면 nullptr 입니다. */
        static AbilityCuePlayerComponent* find( const GameObjectManager& manager );

        /** @brief 큐를 냅니다. 같은 묶음이 나고 있으면 먼저 멈춥니다. */
        void startCue( GameObjectManager& manager, const AbilityCueDef& cueDef, const AbilityCueTarget& target );
        /** @brief 묶음 전체를 멈추고 풀릴 때 내는 항목을 냅니다. */
        void stopCue( GameObjectManager& manager, const AbilityCueDef& cueDef, const AbilityCueTarget& target );

        void onEndPlay() override;
        void onTick( TickContext& context ) override;
        void onWorldOriginShifted( const float3& delta ) override;

    private:
        /** @brief 기다리거나 나고 있는 항목 하나입니다. */
        struct Entry
        {
            shared_ptr<const AbilityCueItemDef> _pItem{};
            unique_ptr<IAbilityCuePlayback>     _pPlayback{}; ///< 비면 아직 지연을 기다린다
            AbilityCueTarget                    _target{};
            TagID                               _rootTag{};   ///< 처음 부른 큐. 이어진 큐의 항목도 이 묶음에 든다
            Countdown                           _remaining{}; ///< 기다리는 동안은 남은 지연, 나는 동안은 남은 수명
            uint32                              _playID{ 0 };

            bool isInGroup( TagID rootTag, const AbilityCueTarget& target ) const
            {
                return _rootTag == rootTag && _target._owner == target._owner && _target._effect == target._effect;
            }
        };

        /** @brief 큐의 항목 가운데 @p bRemoved 때의 것을 목록에 넣거나 바로 냅니다. 이어진 큐는 같은 묶음으로 따라간다. */
        void addItems( GameObjectManager& manager, const AbilityCueDef& cueDef, TagID rootTag, const AbilityCueTarget& target, bool bRemoved );
        /** @brief 지연이 끝난 항목을 거르고 냅니다. 쥐고 있을 재생이 생기면 목록에 넣습니다. */
        void playEntry( GameObjectManager& manager, unique_ptr<Entry> pEntry );
        /** @brief 묶음에 든 항목을 모두 빼고 멈춥니다. */
        void stopGroup( GameObjectManager& manager, TagID rootTag, const AbilityCueTarget& target );
        /** @brief 모든 항목의 시간을 흘리고, 때가 된 것을 내고 끝난 것을 뺍니다. */
        void step( GameObjectManager& manager );
        /** @brief 항목 하나의 시간을 흘립니다. 목록에서 빠질 때(낼 때가 됐거나 끝났다)면 true 입니다. */
        [[nodiscard]] bool updateEntry( GameObjectManager& manager, Entry& inoutEntry ) const;

        /** @brief 대상에 매인 항목인데 대상이 사라졌거나, 대상이 끄는 태그(`stopTag`)를 받았으면 true 입니다. 매이지 않은 원샷은 대상이 죽어도 끝까지 난다. */
        static bool isCancelled( const GameObjectManager& manager, const Entry& entry );
        /** @brief 항목이 나갈 자리입니다. 적은 소켓이 없으면 오류를 한 번 남기고 false 입니다. */
        [[nodiscard]] static bool tryComputePlacement( const GameObjectManager& manager, const Entry& entry, AbilityCuePlacement& outPlacement );
        /** @brief 확률 · 품질 등급 · 조건식을 모두 지나면 true 입니다. */
        static bool canPlay( const GameObjectManager& manager, const Entry& entry );

    private:
        PROPERTY( NoSave )
        vector<unique_ptr<Entry>> _listEntry;
        PROPERTY( NoSave )
        GameSeconds _deltaTime; ///< 틱이 적고 틱 뒤 `step` 이 흘릴 시간
        PROPERTY( NoSave )
        uint32 _lastPlayID;
    };

    AbilityCuePlayerComponent::AbilityCuePlayerComponent( GameObject& owner )
        : Component{ owner }
        , _listEntry{}
        , _deltaTime{}
        , _lastPlayID{ 0 }
    {
    }

    AbilityCuePlayerComponent::~AbilityCuePlayerComponent() = default;

    AbilityCuePlayerComponent* AbilityCuePlayerComponent::find( const GameObjectManager& manager )
    {
        for ( AbilityCuePlayerComponent* pPlayer : manager.getComponentRegistry().getAll<AbilityCuePlayerComponent>() )
        {
            if ( pPlayer->isPendingDestroy() == false )
                return pPlayer;
        }
        return nullptr;
    }

    AbilityCuePlayerComponent* AbilityCuePlayerComponent::getOrCreate( GameObjectManager& manager )
    {
        AbilityCuePlayerComponent* const pFound = find( manager );
        if ( pFound != nullptr )
            return pFound;
        GameObject* const pObject = manager.createGameObject( hashed_string( "AbilityCuePlayer" ) );
        if ( pObject == nullptr )
            return nullptr;
        pObject->setTransient( true );
        return pObject->addComponent<AbilityCuePlayerComponent>();
    }

    void AbilityCuePlayerComponent::startCue( GameObjectManager& manager, const AbilityCueDef& cueDef, const AbilityCueTarget& target )
    {
        if ( target._effect.isValid() )
            stopGroup( manager, cueDef._cueTag, target );
        addItems( manager, cueDef, cueDef._cueTag, target, false );
    }

    void AbilityCuePlayerComponent::stopCue( GameObjectManager& manager, const AbilityCueDef& cueDef, const AbilityCueTarget& target )
    {
        stopGroup( manager, cueDef._cueTag, target );
        // 풀릴 때 내는 항목은 더 풀릴 이펙트가 없다 — 한 번 내고 끝나는 큐로 낸다.
        addItems( manager, cueDef, cueDef._cueTag, AbilityCueTarget{ target._owner, target._position, ActiveEffectHandle{} }, true );
    }

    void AbilityCuePlayerComponent::addItems( GameObjectManager& manager, const AbilityCueDef& cueDef, TagID rootTag, const AbilityCueTarget& target, bool bRemoved )
    {
        for ( const shared_ptr<const AbilityCueItemDef>& pItem : cueDef._listItem )
        {
            if ( pItem->_head._bOnRemoved != bRemoved )
            {
                // 걸릴 때 부른 큐에도 풀릴 때 낼 항목이 있을 수 있다.
                if ( bRemoved && pItem->_pLinkedCue != nullptr )
                    addItems( manager, *pItem->_pLinkedCue, rootTag, target, true );
                continue;
            }
            unique_ptr<Entry> pEntry = make_unique<Entry>();
            pEntry->_pItem           = pItem;
            pEntry->_target          = target;
            pEntry->_rootTag         = rootTag;
            pEntry->_playID          = ++_lastPlayID;
            pEntry->_remaining.start( pItem->_head._delay );
            if ( pEntry->_remaining.isActive() )
                _listEntry.push_back( std::move( pEntry ) );
            else
                playEntry( manager, std::move( pEntry ) );
        }
    }

    void AbilityCuePlayerComponent::playEntry( GameObjectManager& manager, unique_ptr<Entry> pEntry )
    {
        const AbilityCueItemDef&    item = *pEntry->_pItem;
        const AbilityCueItemParams& head = item._head;
        AbilityCuePlacement         placement;
        const bool                  bPlayable = isCancelled( manager, *pEntry ) == false && canPlay( manager, *pEntry ) && tryComputePlacement( manager, *pEntry, placement );
        if ( bPlayable == false )
            return;
        const float3 position = placement._world.getTranslation();

        // 표면은 고르는 항목과 표면에 얹는 항목만 찾는다(광선 하나). 표는 약한 캐시라 표본을 쓰는 동안 쥔다.
        const bool                         bSamplesSurface = item._pContent->needsSurface() || head._listSurface.empty() == false;
        SurfaceSample                      sample;
        SharedAssetRef<SurfaceTypeCatalog> pTable;
        if ( bSamplesSurface )
        {
            pTable               = SurfaceTypeCatalog::findDefault();
            const float3 from    = position + float3{ 0.0f, head._surfaceReach * 0.5f, 0.0f };
            const float3 to      = position - float3{ 0.0f, head._surfaceReach, 0.0f };
            const bool   bFound  = pTable.get() != nullptr && SurfaceSample::trySampleBelow( manager, *pTable, from, to, pEntry->_target._owner.objectID(), false, sample );
            const bool   bListed = bFound && ( head._listSurface.empty() || VectorUtil::contains( head._listSurface, sample._pType->_name ) );
            if ( bListed == false )
                return;
        }

        if ( item._pContent->getLinkedCueTag().isValid() )
        {
            if ( item._pLinkedCue == nullptr )
            {
                SW_LOG_ERROR_ONCE_ID( "AbilityCue.LinkNotResolved", "게임플레이 큐 '%#' 가 부르는 큐 '%#' 가 이어지지 않아 내지 않는다", pEntry->_rootTag.getString(), item._pContent->getLinkedCueTag().getString() );
                return;
            }
            // 풀릴 때 부른 큐도 처음부터 난다(걸릴 때의 항목을 낸다).
            addItems( manager, *item._pLinkedCue, pEntry->_rootTag, AbilityCueTarget{ pEntry->_target._owner, position, pEntry->_target._effect }, false );
            return;
        }

        const bool            bEnds = pEntry->_target._effect.isValid() || head._lifetime.has_value() || head._stopTag.isValid(); // 멈출 때가 정해져 있다
        AbilityCuePlayContext context{ manager };
        context._placement = placement;
        context._pSurface  = bSamplesSurface ? &sample : nullptr;
        context._playID    = pEntry->_playID;
        context._bAttached = head._bAttach;
        context._bHeld     = bEnds || head._bAttach;
        pEntry->_pPlayback = item._pContent->play( context );
        if ( pEntry->_pPlayback == nullptr )
            return;
        if ( bEnds == false && pEntry->_pPlayback->endsByItself() == false )
        {
            SW_LOG_ERROR_ONCE_ID( "AbilityCue.ItemNeverEnds", "게임플레이 큐 '%#' 의 항목 '%#' 은 스스로 끝나지 않는데 lifetime · stopTag 도 풀릴 이펙트도 없어 내지 않는다", pEntry->_rootTag.getString(),
                                  head._type.c_str() );
            pEntry->_pPlayback->stop( manager );
            return;
        }
        pEntry->_remaining.start( head._lifetime.value_or( Duration::zero() ) );
        _listEntry.push_back( std::move( pEntry ) );
    }

    void AbilityCuePlayerComponent::stopGroup( GameObjectManager& manager, TagID rootTag, const AbilityCueTarget& target )
    {
        // 멈추는 일이 오브젝트를 지우고, 지워진 것이 다시 큐를 낼 수 있다 — 먼저 목록에서 뺀 뒤 멈춘다.
        const vector<unique_ptr<Entry>> listStopped = VectorUtil::extractIf( _listEntry, [rootTag, &target]( const unique_ptr<Entry>& pEntry )
        { return pEntry->isInGroup( rootTag, target ); } );
        for ( const unique_ptr<Entry>& pEntry : listStopped )
        {
            if ( pEntry->_pPlayback != nullptr )
                pEntry->_pPlayback->stop( manager );
        }
    }

    void AbilityCuePlayerComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _listEntry.empty() )
            return;
        _deltaTime = context.getDeltaTime();
        context.deferPostTickOnComponent( *this, []( AbilityCuePlayerComponent& player, GameObjectManager& manager )
        { player.step( manager ); } );
    }

    void AbilityCuePlayerComponent::step( GameObjectManager& manager )
    {
        vector<unique_ptr<Entry>> listLeaving = VectorUtil::extractIf( _listEntry, [this, &manager]( const unique_ptr<Entry>& pEntry )
        { return updateEntry( manager, *pEntry ); } );
        for ( unique_ptr<Entry>& pEntry : listLeaving )
        {
            if ( pEntry->_pPlayback != nullptr )
                pEntry->_pPlayback->stop( manager );
            else
                playEntry( manager, std::move( pEntry ) );
        }
    }

    bool AbilityCuePlayerComponent::updateEntry( GameObjectManager& manager, Entry& inoutEntry ) const
    {
        if ( isCancelled( manager, inoutEntry ) )
            return true;
        const bool bTimeOver = inoutEntry._remaining.update( _deltaTime ); // 기다리는 항목은 낼 때, 나는 항목은 수명이 끝난 때다
        if ( bTimeOver || inoutEntry._pPlayback == nullptr )
            return bTimeOver;
        if ( inoutEntry._pItem->_head._bAttach )
        {
            AbilityCuePlacement placement;
            if ( tryComputePlacement( manager, inoutEntry, placement ) )
                inoutEntry._pPlayback->move( manager, placement );
        }
        return inoutEntry._pPlayback->update( manager, _deltaTime ) == false;
    }

    void AbilityCuePlayerComponent::onEndPlay()
    {
        const vector<unique_ptr<Entry>> listEntry = std::move( _listEntry );
        _listEntry.clear();
        GameObjectManager* const pManager = findMutableManager();
        for ( const unique_ptr<Entry>& pEntry : listEntry )
        {
            if ( pManager != nullptr && pEntry->_pPlayback != nullptr )
                pEntry->_pPlayback->stop( *pManager );
        }
        Component::onEndPlay();
    }

    void AbilityCuePlayerComponent::onWorldOriginShifted( const float3& delta )
    {
        for ( const unique_ptr<Entry>& pEntry : _listEntry )
        {
            pEntry->_target._position += delta;
        }
    }

    bool AbilityCuePlayerComponent::isCancelled( const GameObjectManager& manager, const Entry& entry )
    {
        const AbilityCueItemParams& head   = entry._pItem->_head;
        const GameObject* const     pOwner = manager.resolveGameObject( entry._target._owner );
        if ( pOwner == nullptr )
            return head._bAttach || entry._target._effect.isValid() || head._stopTag.isValid();
        return head._stopTag.isValid() && pOwner->getTags().hasTag( head._stopTag );
    }

    bool AbilityCuePlayerComponent::tryComputePlacement( const GameObjectManager& manager, const Entry& entry, AbilityCuePlacement& outPlacement )
    {
        const AbilityCueItemParams& head   = entry._pItem->_head;
        const GameObject* const     pOwner = manager.resolveGameObject( entry._target._owner );
        if ( head._socket.empty() == false )
        {
            float4x4   socketWorld;
            const bool bFound = pOwner != nullptr && SocketSetComponent::tryGetSocketWorldTransform( *pOwner, head._socket, socketWorld );
            if ( bFound == false )
            {
                SW_LOG_ERROR_ONCE_ID( "AbilityCue.SocketMissing", "게임플레이 큐 '%#' 의 항목 '%#' 이 붙을 소켓 '%#' 이 대상에 없어 내지 않는다", entry._rootTag.getString(), head._type.c_str(), head._socket.c_str() );
                return false;
            }
            outPlacement = AbilityCuePlacement{ float4x4::makeTranslation( head._offset ) * socketWorld, true };
            return true;
        }
        const optional<float3> ownerPosition = head._bAttach && pOwner != nullptr ? pOwner->findWorldPosition() : nullopt;
        outPlacement                         = AbilityCuePlacement{ float4x4::makeTranslation( ownerPosition.value_or( entry._target._position ) + head._offset ), false };
        return true;
    }

    bool AbilityCuePlayerComponent::canPlay( const GameObjectManager& manager, const Entry& entry )
    {
        const AbilityCueItemParams& head = entry._pItem->_head;
        const uint32                seed = RandomMix::mix32( entry._playID );
        if ( head._chance < 1.0f && RandomMix::toUnitFloatExclusive( seed ) >= head._chance )
            return false;
        if ( head._listQuality.empty() == false )
        {
            const AssetTagSet tags     = GameInstanceSubsystem::getSubsystem<AssetTags>().capture();
            bool              bMatches = false;
            for ( const hashed_string& quality : head._listQuality )
            {
                bMatches = bMatches || tags.contains( kQualityAxis, quality.view() );
            }
            if ( bMatches == false )
                return false;
        }
        if ( entry._pItem->_condition.isEmpty() )
            return true;
        GameplayContext         context;
        const GameObject* const pOwner = manager.resolveGameObject( entry._target._owner );
        context.setSeed( seed );
        if ( pOwner != nullptr )
            PlayerConditions::fill( *pOwner, &manager, context );
        else
            GameConditions::fillFlags( &manager, nullptr, context ); // 대상이 죽은 원샷도 월드 플래그는 읽는다
        return entry._pItem->_condition.evaluate( context );
    }

    /**
     * @class AbilityCueSink
     * @brief 어빌리티 게임플레이 큐의 연출을 씬의 재생기(`AbilityCuePlayerComponent`)에 넘깁니다(`IAbilityCueSink`). 상태가 없다.
     * @details 이름 해시가 함수 서명 글이라 익명 이름공간이 아닌 `sw` 에 둔다. 전용 서버는 이 소스를 짓지 않아 창구가 없다.
     */
    class AbilityCueSink final : public IAbilityCueSink
    {
    public:
        static constexpr const utf8* kModuleProviderName = "AbilityCueSink";

        void presentCue( const GameObjectManager& manager, const AbilityCueDef& cueDef, const AbilityCueTarget& target ) override
        {
            if ( cueDef._listItem.empty() )
                return;
            const shared_ptr<const Request> pRequest = sw::make_shared<const Request>( Request{ cueDef, target } );
            manager.executeOrDeferPostTickOnScene( [pRequest]( GameObjectManager& sceneManager )
            {
                AbilityCuePlayerComponent* const pPlayer = AbilityCuePlayerComponent::getOrCreate( sceneManager );
                if ( pPlayer != nullptr )
                    pPlayer->startCue( sceneManager, pRequest->_cue, pRequest->_target );
            } );
        }

        void stopCue( const GameObjectManager& manager, const AbilityCueDef& cueDef, const AbilityCueTarget& target ) override
        {
            const shared_ptr<const Request> pRequest = sw::make_shared<const Request>( Request{ cueDef, target } );
            manager.executeOrDeferPostTickOnScene( [pRequest]( GameObjectManager& sceneManager )
            {
                // 재생기는 큐를 처음 낼 때 선다. 없으면 멈출 것도 없지만, 읽어 온 이펙트가 풀릴 때 내는 항목은 있을 수 있다.
                AbilityCuePlayerComponent* const pPlayer = AbilityCuePlayerComponent::getOrCreate( sceneManager );
                if ( pPlayer != nullptr )
                    pPlayer->stopCue( sceneManager, pRequest->_cue, pRequest->_target );
            } );
        }

    private:
        /** @brief 틱 뒤로 넘기는 큐 하나입니다. 델리게이트 인라인 버퍼(40 B)에 들지 않으므로 공유 상태로 붙잡는다. */
        struct Request
        {
            AbilityCueDef    _cue{};
            AbilityCueTarget _target{};
        };
    };

    SW_MODULE_PROVIDER( Engine, AbilityCueSink, IAbilityCueSink );
} // namespace sw

#include "AbilityCueSink.cpp.gen.inl"
