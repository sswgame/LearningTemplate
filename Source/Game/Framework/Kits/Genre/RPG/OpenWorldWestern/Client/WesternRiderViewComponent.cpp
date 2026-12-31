#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Client/WesternRiderViewComponent.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternGameModeComponent.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/Component/WesternHorseComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleSeatComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class WesternHUDViewModel
     * @brief 서부극 플레이어 HUD 의 뷰모델입니다. `WesternRiderViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details 칸은 승마의 것이라 키트가 가집니다. 슈터의 무기 이름 · 체력 칸을 빌려 쓰지 않습니다(한 HUD 에 뷰모델 하나, `HUDControllerComponent::attachViewModel`).
     *          `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 바인딩은 바뀐 칸만 씁니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Western HUD View Model" )
    class WesternHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Ride Status", Tooltip = "One line about the ride: on foot, or the horse, its gait and speed" )
        string _rideStatus{}; ///< 탑승 상태 한 줄입니다(걸어 다니는 중 · 탄 말과 걸음새 · 조작 안내). 현지화하지 않은 글입니다
        PROPERTY( DisplayName = "Outlaw Status", Tooltip = "One line about honor, the law, pelts, money and hunger; empty while nothing happened" )
        string _outlawStatus{}; ///< 명예 · 수배 · 현상금 · 가죽 · 돈 · 허기 한 줄입니다. 아무 일도 없으면 빈 글이라 그려지지 않습니다. 현지화하지 않은 글입니다
        PROPERTY( DisplayName = "Stamina" )
        int32 _stamina{ 0 }; ///< 말 스태미나(보이는 정수 — 소수는 올림)와 비율(0..1, 막대)입니다. 말에 타지 않았으면 0 입니다
        PROPERTY( DisplayName = "Stamina Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _staminaRatio{ 0.0f };
    };

    // OpenWorldWestern 키트의 글(엔진 현지화 폴더의 `kits/open_world_western/`) — 이 모듈이 올라온 동안 조회 사슬에 든다(언리얼 플러그인 현지화 타깃)
    SW_STATIC_REGISTRATION( LocalizationModuleProject, OpenWorldWesternKit, "common/localization/kits/open_world_western/open_world_western.locproject.xml" );

    WesternRiderViewComponent::WesternRiderViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&WesternRiderViewComponent::updateView>() )
        , _bOutlawCached{ SW_FALSE }
        , _bRideCached{ SW_FALSE }
        , _outlawKey{}
        , _outlawText{}
        , _rideKey{}
        , _rideText{}
    {
    }

    WesternRiderViewComponent::~WesternRiderViewComponent() = default;

    void WesternRiderViewComponent::updateView( GameObjectManager& manager, const WesternGameModeComponent& director )
    {
        const PawnComponent* const pPlayerPawn = director.findPlayerPawn();
        if ( pPlayerPawn == nullptr )
            return;
        updateCameraFocus( manager, *pPlayerPawn );
        updateHUD( director, *pPlayerPawn );
    }

    void WesternRiderViewComponent::updateCameraFocus( GameObjectManager& manager, const PawnComponent& playerPawn )
    {
        // 카메라 디렉터는 뒤 그룹(PostPhysics)의 틱 뒤에 이 초점을 읽는다. 탔으면 기수 루트가 말 좌석에 붙어 있으므로 같은 자리를 따라간다.
        CameraDirectorComponent* const pRig        = CameraDirectorComponent::findOnObject( manager, _cameraRig );
        const SceneComponent* const    pPlayerRoot = playerPawn.findOwnerScene();
        if ( pRig == nullptr || pPlayerRoot == nullptr )
            return;
        // 높이는 걸으면 기수 발, 탔으면 말 발이다 - 0 으로 두면 언덕에서 카메라가 기수를 놓친다.
        const VehicleSeatComponent* const pSeat       = VehicleSeatComponent::findSeatOf( playerPawn );
        const SceneComponent* const       pMountRoot  = pSeat != nullptr ? pSeat->findOwnerScene() : nullptr;
        const SceneComponent&             groundScene = pMountRoot != nullptr ? *pMountRoot : *pPlayerRoot;
        const float3                      position    = pPlayerRoot->getWorldPosition();
        pRig->setFocusPoint( float3{ position._x, groundScene.getWorldPosition()._y, position._z } );
    }

    string WesternRiderViewComponent::formatOutlawStatus( const WesternGameModeComponent& director ) const
    {
        const WesternOutlaw*  pOutlaw  = director.findOutlaw();
        const WesternCatalog* pCatalog = director.findWesternCatalog();
        if ( pOutlaw == nullptr || pCatalog == nullptr )
            return string{};
        const FactionDef*      pHonor         = pCatalog->getHonorReputation().find( WesternCatalog::getHonorFactionKey() );
        const int32            startHonor     = pHonor != nullptr ? pHonor->_startValue : 0;
        const WesternSurvival& survival       = pOutlaw->getSurvival();
        const bool             bLowCore       = survival.getCore( WesternCore::Health ) < _lowCoreWarning || survival.getCore( WesternCore::Stamina ) < _lowCoreWarning;
        const bool             bNothingToShow = pOutlaw->getHonorValue() == startHonor && pOutlaw->getWantedLevel() == 0 && pOutlaw->getBounty() == 0 && pOutlaw->getPeltCount() == 0 && pOutlaw->getCarcassCount() == 0 && bLowCore == false;
        if ( bNothingToShow )
            return string{};
        vector<string> listPart{ SW_LOCALIZED_MESSAGE( "Western", "Honor" ).addInteger( "honor", pOutlaw->getHonorValue() ).addKey( "tier", pOutlaw->getHonorTierName().c_str() ).str() };
        if ( pOutlaw->getWantedLevel() > 0 )
            listPart.push_back( SW_LOCALIZED_MESSAGE( "Western", "Wanted" ).addInteger( "level", pOutlaw->getWantedLevel() ).str() );
        if ( pOutlaw->getBounty() > 0 )
            listPart.push_back( SW_LOCALIZED_MESSAGE( "Western", "Bounty" ).addInteger( "amount", pOutlaw->getBounty() ).str() );
        if ( pOutlaw->getCarcassCount() > 0 )
            listPart.push_back( SW_LOCALIZED_MESSAGE( "Western", "Carcasses" ).addInteger( "count", pOutlaw->getCarcassCount() ).str() );
        if ( pOutlaw->getPeltCount() > 0 )
            listPart.push_back( SW_LOCALIZED_MESSAGE( "Western", "Pelts" ).addInteger( "count", pOutlaw->getPeltCount() ).str() );
        listPart.push_back( SW_LOCALIZED_MESSAGE( "Western", "Money" ).addInteger( "amount", pOutlaw->getMoney() ).str() );
        if ( bLowCore )
            listPart.push_back( SW_LOCKEYREF( "Western", "Hungry" ) );
        return LocalizedMessage::join( " - ", listPart );
    }

    const string& WesternRiderViewComponent::refreshOutlawStatus( const WesternGameModeComponent& director )
    {
        OutlawStatusKey      key;
        const WesternOutlaw* pOutlaw = director.findOutlaw();
        if ( pOutlaw != nullptr )
        {
            const WesternSurvival& survival = pOutlaw->getSurvival();
            key._bPresent                   = true;
            key._honor                      = pOutlaw->getHonorValue();
            key._tier                       = pOutlaw->getHonorTierName();
            key._wanted                     = pOutlaw->getWantedLevel();
            key._bounty                     = pOutlaw->getBounty();
            key._carcass                    = pOutlaw->getCarcassCount();
            key._pelt                       = pOutlaw->getPeltCount();
            key._money                      = pOutlaw->getMoney();
            key._bLowCore                   = survival.getCore( WesternCore::Health ) < _lowCoreWarning || survival.getCore( WesternCore::Stamina ) < _lowCoreWarning;
        }
        if ( _bOutlawCached == SW_FALSE || ( key == _outlawKey ) == false )
        {
            _outlawText    = formatOutlawStatus( director );
            _outlawKey     = key;
            _bOutlawCached = SW_TRUE;
        }
        return _outlawText;
    }

    void WesternRiderViewComponent::updateHUD( const WesternGameModeComponent& director, const PawnComponent& playerPawn )
    {
        WesternHUDViewModel* const pViewModel = &ensureHUDViewModel<WesternHUDViewModel>();
        pViewModel->set( pViewModel->_outlawStatus, refreshOutlawStatus( director ) );
        const VehicleSeatComponent* pSeat        = VehicleSeatComponent::findSeatOf( playerPawn );
        const GameObject*           pHorseObject = pSeat != nullptr ? &pSeat->getOwner() : nullptr;
        if ( pHorseObject == nullptr )
        {
            pViewModel->set( pViewModel->_rideStatus, string_view( SW_LOCKEYREF( "Western", "OnFoot" ) ) );
            pViewModel->setCeil( pViewModel->_stamina, 0.0f );
            pViewModel->setRatio( pViewModel->_staminaRatio, 0.0f );
            return;
        }
        const MountMovementComponent* pMovement       = pHorseObject->getComponent<MountMovementComponent>();
        const WesternHorseComponent*  pHorseComponent = pHorseObject->getComponent<WesternHorseComponent>();
        const WesternHorse*           pHorse          = pHorseComponent != nullptr ? pHorseComponent->findHorse() : nullptr;
        const MountGait               gait            = pMovement != nullptr ? pMovement->getGait() : MountGait::Idle;
        const float32                 speed           = pMovement != nullptr ? pMovement->getForwardSpeed() : 0.0f;
        RideStatusKey                 rideKey;
        rideKey._horse       = pHorseObject->getName();
        rideKey._gait        = gait;
        rideKey._scaledSpeed = MathUtil::roundToIntClamped<int32>( speed * RideStatusKey::kSpeedScale );
        if ( _bRideCached == SW_FALSE || ( rideKey == _rideKey ) == false )
        {
            _rideText    = SW_LOCALIZED_MESSAGE( "Western", "Riding" ).addText( "horse", pHorseObject->getName().c_str() ).addKey( "gait", LocalizedText::makeEnumKey( gait ) ).addDecimal( "speed", static_cast<float64>( speed ), 1 ).str();
            _rideKey     = rideKey;
            _bRideCached = SW_TRUE;
        }
        pViewModel->set( pViewModel->_rideStatus, _rideText );
        pViewModel->setCeil( pViewModel->_stamina, pHorse != nullptr ? pHorse->getStamina().getValue() : 0.0f );
        pViewModel->setRatio( pViewModel->_staminaRatio, pHorse != nullptr ? pHorse->getStamina().getRatio() : 0.0f );
    }
} // namespace sw

#include "WesternRiderViewComponent.cpp.gen.inl"
