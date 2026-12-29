#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternHorseComponent.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/RaisingComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/MountMovementComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

#include <utility>

namespace sw
{
    namespace
    {
        /** @brief 말 상태(스태미나 · 유대)를 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다). */
        const StatefulComponentAutoRegister<WesternHorseComponent> s_horseStateRegistration{ "WesternHorseComponent" };

        /** @brief 말 사건을 한 줄 로그로 남깁니다(유대 단계 · 능력 · 지침 · 겁). */
        void logHorseEvent( const utf8* pHorseName, const WesternHorse::Event& horseEvent )
        {
            switch ( horseEvent._type )
            {
                case WesternHorse::Event::Type::BondLevelUp:
                {
                    SW_LOG_INFO_ID( "WesternHorse.BondLevel", "[Western] %# bond level %#", pHorseName, horseEvent._value );
                    break;
                }
                case WesternHorse::Event::Type::AbilityUnlocked:
                {
                    SW_LOG_INFO_ID( "WesternHorse.Learned", "[Western] %# learned %#", pHorseName, horseEvent._ability.c_str() );
                    break;
                }
                case WesternHorse::Event::Type::Exhausted:
                {
                    SW_LOG_INFO_ID( "WesternHorse.OutBreathNoGallop", "[Western] %# is out of breath - no gallop until it recovers", pHorseName );
                    break;
                }
                case WesternHorse::Event::Type::Spooked:
                {
                    SW_LOG_INFO_ID( "WesternHorse.RearsUp", "[Western] %# rears up", pHorseName );
                    break;
                }
                case WesternHorse::Event::Type::ThrewRider:
                {
                    SW_LOG_INFO_ID( "WesternHorse.ThrewRider", "[Western] %# threw its rider", pHorseName );
                    break;
                }
            }
        }
    } // namespace

    WesternHorseComponent::WesternHorseComponent( GameObject& owner )
        : GameComponent{ owner }
        , _horse{}
        , _restore{}
        , _bFailed{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    WesternHorseComponent::~WesternHorseComponent() = default;

    void WesternHorseComponent::onEndPlay()
    {
        _horse.reset();
        _restore.close();
        Component::onEndPlay();
    }

    void WesternHorseComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _bFailed == SW_TRUE || hasBegunPlay() == false ) // 편집 중인 에디터도 틱을 부른다 — 디렉터가 열리기 전이라 카탈로그가 없다
            return;
        if ( _horse.has_value() == false )
        {
            if ( initializeHorse() == false )
            {
                _bFailed = SW_TRUE;
                return;
            }
            (void)_restore.open( *this );
        }
        WesternHorse& horse = *_horse;
        ride( horse, context.getDeltaTime().count() );
        horse.update( context.getDeltaTime(), std::exchange( _pendingGameHours, 0.0f ) );
        vector<WesternHorse::Event> listEvent;
        horse.pollEvents( listEvent );
        for ( const WesternHorse::Event& horseEvent : listEvent )
        {
            logHorseEvent( getOwnerName().c_str(), horseEvent );
        }
    }

    bool WesternHorseComponent::initializeHorse()
    {
        const WesternGameModeComponent* pGameMode = findGameMode<WesternGameModeComponent>();
        const WesternCatalog*           pCatalog  = pGameMode != nullptr ? pGameMode->findWesternCatalog() : nullptr;
        const ItemCatalog*              pItems    = pGameMode != nullptr ? pGameMode->findItemCatalog() : nullptr;
        const utf8*                     pName     = getOwnerName().c_str();
        if ( pCatalog == nullptr || pItems == nullptr ) // 둘은 디렉터가 함께 연다
        {
            SW_LOG_ERROR_ID( "WesternHorse.HorseNoWesternCatalog", "[Western] horse '%#' has no western catalog - %#", pName, pGameMode == nullptr ? "Game Mode does not point at a western game mode" : "the game mode did not start" );
            return false;
        }
        // 모르는 활동은 돌봄이 말없이 건너뛴다. 씬 데이터 오류라 말을 열 때 멈춘다.
        if ( const RaisingComponent* const pRaising = getOwner().getComponent<RaisingComponent>() )
        {
            for ( const RaisingActivityDef& activity : pRaising->getActivities() )
            {
                if ( WesternHorse::isCareActivity( activity._id ) )
                    continue;
                SW_LOG_ERROR_ID( "WesternHorse.UnknownCareActivity", "[Western] 말 '%#' 의 RaisingComponent 활동 '%#' 은 말이 모르는 돌봄입니다", pName, activity._id.c_str() );
                return false;
            }
        }
        _horse = WesternHorse::make( *pCatalog, *pItems, _breed.key(), static_cast<uint32>( _seed ) );
        if ( _horse.has_value() == false )
        {
            SW_LOG_ERROR_ID( "WesternHorse.HorseBreedNotWestern", "[Western] horse '%#' breed '%#' is not in the western catalog", pName, _breed.c_str() );
            return false;
        }
        return true;
    }

    void WesternHorseComponent::ride( WesternHorse& horse, float32 deltaTime )
    {
        MountMovementComponent* pMovement = getOwner().getComponent<MountMovementComponent>();
        if ( pMovement == nullptr )
            return;
        horse.setRidden( pollRidden() );
        // 유대 능력이 없는 말은 질주하지 않는다.
        const bool bCanGallop = _gallopAbility.empty() || horse.hasAbility( _gallopAbility );
        pMovement->setMaxGait( bCanGallop ? MountGait::Gallop : MountGait::Canter );
        if ( pMovement->getGait() == MountGait::Gallop )
        {
            if ( horse.gallop( deltaTime ) == false )
                pMovement->setGallopAllowed( false );
        }
        else if ( pMovement->isGallopAllowed() == false && horse.getStamina().getRatio() >= _resumeGallopRatio )
        {
            pMovement->setGallopAllowed( true );
        }
    }

    hashed_string WesternHorseComponent::care( const hashed_string& foodID )
    {
        if ( _horse.has_value() == false )
            return {};
        RaisingComponent* const pRaising = getOwner().getComponent<RaisingComponent>();
        if ( pRaising == nullptr )
        {
            SW_LOG_ERROR_ID( "WesternHorse.NoRaising", "[Western] 말 '%#' 에 RaisingComponent 가 없어 돌볼 수 없다", getOwner().getName().c_str() );
            return {};
        }
        for ( const RaisingActivityDef& activity : pRaising->getActivities() )
        {
            if ( _horse->canCare( activity._id, foodID ) == false )
                continue;
            if ( pRaising->perform( activity._id ) != RaisingResult::Done )
                continue;
            const bool bApplied = _horse->applyCare( activity._id, foodID );
            return bApplied ? activity._id : hashed_string{};
        }
        return {};
    }

    bool WesternHorseComponent::grantBond( int32 experience )
    {
        if ( _horse.has_value() == false || experience <= 0 )
            return false;
        _horse->addBondXP( static_cast<float32>( experience ) );
        return true;
    }

    bool WesternHorseComponent::scare( float32 amount )
    {
        if ( _horse.has_value() == false || amount <= 0.0f )
            return false;
        (void)frighten( amount ); // 반응은 말의 이벤트 로그와 좌석이 보인다
        return true;
    }

    bool WesternHorseComponent::breedWith( WesternHorseComponent& partner )
    {
        const bool bOpen = _horse.has_value() && partner._horse.has_value();
        return bOpen && _horse->breed( *partner._horse );
    }

    WesternHorseReaction WesternHorseComponent::frighten( float32 amount )
    {
        if ( _horse.has_value() == false )
            return WesternHorseReaction::Calm;
        return throwRidersOnBucked( _horse->frighten( amount ) );
    }

    WesternHorseReaction WesternHorseComponent::applyDamage( float32 amount )
    {
        if ( _horse.has_value() == false )
            return WesternHorseReaction::Calm;
        return throwRidersOnBucked( _horse->takeDamage( amount ) );
    }

    WesternHorseReaction WesternHorseComponent::throwRidersOnBucked( WesternHorseReaction reaction )
    {
        const GameObjectManager* pManager = findManager();
        if ( reaction == WesternHorseReaction::Bucked && pManager != nullptr )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( WesternHorseComponent& component )
            { component.throwRiders(); } );
        }
        return reaction;
    }

    void WesternHorseComponent::throwRiders()
    {
        GameObject&        owner    = getOwner();
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr || GameplayAuthorityInfo::hasAuthority( GameplayAuthority::Server, *pManager ) == false )
            return; // 탑승은 서버가 정해 복제하는 상태라 접속한 클라이언트의 월드는 바꾸지 않는다
        // 이 말 오브젝트의 좌석만 훑는다(씬 전체 좌석을 보지 않는다). 내린 탑승자를 먼저 모은 뒤에 내린다.
        vector<GameObjectHandle> listRider;
        owner.forEachComponentOfType<VehicleSeatComponent>(
            [&listRider]( VehicleSeatComponent* pSeat )
        {
            if ( pSeat->isFree() == false )
                listRider.push_back( pSeat->getOccupant() );
        } );
        for ( const GameObjectHandle& rider : listRider )
        {
            GameObject*    pRider     = pManager->resolveGameObject( rider );
            PawnComponent* pRiderPawn = pRider != nullptr ? pRider->getComponent<PawnComponent>() : nullptr;
            if ( pRiderPawn != nullptr )
                (void)VehicleSeatComponent::dismount( *pRiderPawn, true );
        }
    }

    bool WesternHorseComponent::pollRidden()
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return false;
        const VehicleSeatComponent* pSeat = _driverSeat.isValid() ? pManager->resolveComponent( _driverSeat ) : nullptr;
        if ( pSeat == nullptr || pSeat->isDriverSeat() == false )
        {
            // 말 오브젝트의 컴포넌트 훑기는 처음 한 번(좌석이 사라지면 다시)이다 — 매 틱 훑지 않는다.
            pSeat = VehicleSeatComponent::findDriverSeat( &getOwner() );
            if ( pSeat != nullptr )
                _driverSeat = TComponentHandle<VehicleSeatComponent>{ pSeat };
        }
        return pSeat != nullptr && pSeat->isFree() == false;
    }

    void WesternHorseComponent::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        uint8 bOpened = _horse.has_value() ? SW_TRUE : SW_FALSE;
        io.flag( bOpened );
        if ( bOpened == SW_TRUE )
        {
            if ( io.validateFilled( _horse ) == false ) // 말을 연 뒤에 복원한다(`_restore`)
                return;
            io.valueAtomic( *_horse );
        }
        io.end();
    }
} // namespace sw
