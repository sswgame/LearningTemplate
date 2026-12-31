#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Kits/Genre/Sports/Fishing/Component/FishingGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Sports/Fishing/FishingCatalog.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class FishingHUDViewModel
     * @brief 낚시 대회 HUD 의 뷰모델입니다. `FishingViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Fishing HUD View Model" )
    class FishingHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Time Left" )
        int32 _timeLeft{ 0 }; ///< 대회의 남은 초입니다(올림)
        PROPERTY( DisplayName = "Weight" )
        int32 _weight{ 0 }; ///< 내가 잡은 무게의 합(g)입니다
        PROPERTY( DisplayName = "Placement" )
        int32 _placement{ 0 }; ///< 지금 순위입니다(1 부터)
        PROPERTY( DisplayName = "Cast Power" )
        int32 _castPower{ 0 }; ///< 모으고 있는 세기(%)입니다
        PROPERTY( DisplayName = "Tension" )
        int32 _tension{ 0 }; ///< 줄 장력(%)입니다. 100 이면 끊어집니다
        PROPERTY( DisplayName = "Line Length" )
        int32 _lineLength{ 0 }; ///< 감아야 할 줄(m)입니다(올림)
        PROPERTY( DisplayName = "Bite Visibility" )
        WidgetVisibility _biteVisibility{ WidgetVisibility::Collapsed }; ///< 입질 동안만 보입니다
    };

    /**
     * @class FishingViewComponent
     * @brief 버튼 하나를 디렉터에 넘기고, 물가의 참가자와 물 위의 찌를 원시 도형으로 보입니다.
     */
    REFLECT( Category = "Fishing", DisplayName = "Fishing View", Tooltip = "Client side of a fishing contest: passes the one button to the director, shows the anglers and their floats and fills the HUD" )
    class FishingViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kWaterThickness     = 0.2f; ///< 물판의 두께(m). 윗면이 높이 0 에 온다
        static constexpr float32 kParticipantSpacing = 4.0f; ///< 참가자 사이(m)
        static constexpr float32 kParticipantHeight  = 1.8f;
        static constexpr float32 kParticipantWidth   = 0.7f;
        static constexpr float32 kFloatSize          = 0.6f;

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit FishingViewComponent( GameObject& owner );
        ~FishingViewComponent() override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 내고 모습과 HUD 를 맞춥니다. */
        void updateView( GameObjectManager& manager, FishingGameModeComponent& director );
        void submitInput( const GameModeInput& input, FishingGameModeComponent& director ) const;
        void showMatch( GameObjectManager& manager, const FishingGameModeComponent& director );
        void updateHUD( const FishingGameModeComponent& director );

    private:
        PROPERTY( Required, Category = "Input", DisplayName = "Fish Action", Tooltip = "InputMap action of the one button: hold and release to cast, press on a bite, hold to reel (required)" )
        hashed_string _fishAction{};
        PROPERTY( Required, Category = "View", DisplayName = "Box Prefab", Tooltip = "Unit box used for the water, the anglers and the floats" )
        AssetRef<PrefabAsset> _boxPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Water Color" )
        SRGBColor _waterColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Player Color" )
        SRGBColor _playerColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Rival Color" )
        SRGBColor _rivalColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Float Color" )
        SRGBColor _floatColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Bite Color", Tooltip = "Float color while a fish bites or fights" )
        SRGBColor _biteColor{};

        PROPERTY( NoSave )
        PrefabViewPool _waterViews;
        PROPERTY( NoSave )
        PrefabViewPool _participantViews;
        PROPERTY( NoSave )
        PrefabViewPool _floatViews;
    };

    FishingViewComponent::FishingViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&FishingViewComponent::updateView, &FishingViewComponent::submitInput>() )
        , _waterViews{ *this }
        , _participantViews{ *this }
        , _floatViews{ *this }
    {
    }

    FishingViewComponent::~FishingViewComponent() = default;

    void FishingViewComponent::updateView( GameObjectManager& manager, FishingGameModeComponent& director )
    {
        dispatchInput( manager, director );
        drawFrame( manager, &FishingViewComponent::showMatch, manager, director );
        updateHUD( director );
    }

    void FishingViewComponent::submitInput( const GameModeInput& input, FishingGameModeComponent& director ) const
    {
        (void)director.submitPlayerInput( input.isActionDown( _fishAction ) ); // 받는지는 부른 쪽이 보았다
    }

    void FishingViewComponent::showMatch( GameObjectManager& manager, const FishingGameModeComponent& director )
    {
        // 물가는 Z 0 이고 던지는 쪽이 +Z 다. 찌는 감아야 할 줄만큼 떨어져 뜬다.
        const vector<FishingParticipant>& listParticipant = director.getMatch().getParticipants();
        const FishingCatalog&             catalog         = *director.findCatalog(); // 열린 판에서만 그린다
        const float32                     waterLength     = catalog.getRod()._castDistance + catalog.getZones().back()._depth;
        const float32                     waterWidth      = kParticipantSpacing * static_cast<float32>( listParticipant.size() );
        const AbsolutePosition            waterCenter{
            float3{ 0.0f, -kWaterThickness * 0.5f, waterLength * 0.5f }
        };
        (void)_waterViews.show( manager, _boxPrefab, waterCenter, float3{ waterWidth, kWaterThickness, waterLength }, 0.0f, _waterColor );
        for ( int32 player = 0; player < static_cast<int32>( listParticipant.size() ); ++player )
        {
            const FishingParticipant& participant = listParticipant[static_cast<size_t>( player )];
            const float32             x           = ( static_cast<float32>( player ) + 0.5f ) * kParticipantSpacing - waterWidth * 0.5f;
            const SRGBColor&          color       = player == FishingGameModeComponent::kLocalPlayer ? _playerColor : _rivalColor;
            (void)_participantViews.show( manager, _boxPrefab, AbsolutePosition{
                                                                   float3{ x, kParticipantHeight * 0.5f, -kParticipantWidth }
            },
                                          float3{ kParticipantWidth, kParticipantHeight, kParticipantWidth }, 0.0f, color );
            const bool bLineOut = participant._phase == FishingPhase::Waiting || participant._phase == FishingPhase::Fighting;
            if ( bLineOut == false )
                continue;
            const bool bFishOn = participant._bite.isOpen() || participant._phase == FishingPhase::Fighting;
            (void)_floatViews.show( manager, _boxPrefab, AbsolutePosition{
                                                             float3{ x, 0.0f, participant._lineLength }
            },
                                    float3{ kFloatSize, kFloatSize, kFloatSize }, 0.0f, bFishOn ? _biteColor : _floatColor );
        }
    }

    void FishingViewComponent::updateHUD( const FishingGameModeComponent& director )
    {
        constexpr float32         kPercent    = 100.0f;
        constexpr int32           kPlayer     = FishingGameModeComponent::kLocalPlayer;
        FishingHUDViewModel&      hud         = ensureHUDViewModel<FishingHUDViewModel>();
        const FishingMatch&       match       = director.getMatch();
        const FishingParticipant& participant = match.getParticipants()[static_cast<size_t>( kPlayer )];
        hud.setCeil( hud._timeLeft, match.getMatch().getRemaining() );
        hud.set( hud._weight, match.getScore( kPlayer ) );
        hud.set( hud._placement, match.computePlacement( kPlayer ) );
        hud.set( hud._castPower, MathUtil::roundToInt<int32>( match.getCastPower( kPlayer ) * kPercent ) );
        hud.set( hud._tension, MathUtil::roundToInt<int32>( participant._tension * kPercent ) );
        hud.setCeil( hud._lineLength, participant._lineLength );
        hud.setShown( hud._biteVisibility, participant._bite.isOpen() );
    }
} // namespace sw

#include "FishingViewComponent.cpp.gen.inl"
