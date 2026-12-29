#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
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
#include "Game/Framework/Kits/Genre/Casual/KartRacing/Component/KartGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class KartGameModeComponent;
    class KartHUDViewModel;

    /**
     * @class KartHUDViewModel
     * @brief 카트 경기 HUD 의 뷰모델입니다. `KartRaceViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 바인딩은 바뀐 칸만 씁니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "KartRacing HUD View Model" )
    class KartHUDViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Place" )
        int32 _place{ 0 }; ///< 지금 순위입니다(1 부터)
        PROPERTY( DisplayName = "Racer Count" )
        int32 _racerCount{ 0 }; ///< 달리는 차 수입니다
        PROPERTY( DisplayName = "Lap" )
        int32 _lap{ 0 }; ///< 지금 바퀴입니다
        PROPERTY( DisplayName = "Lap Count" )
        int32 _lapCount{ 0 }; ///< 마칠 바퀴 수입니다
        PROPERTY( DisplayName = "Speed" )
        int32 _speed{ 0 }; ///< 속도입니다(km/h)
        PROPERTY( DisplayName = "Countdown" )
        int32 _countdown{ 0 }; ///< 출발까지 남은 초입니다(올림)
        PROPERTY( DisplayName = "Countdown Visibility" )
        WidgetVisibility _countdownVisibility{ WidgetVisibility::Collapsed }; ///< 카운트다운을 보이거나 숨깁니다
        PROPERTY( DisplayName = "Item Visibility" )
        WidgetVisibility _itemVisibility{ WidgetVisibility::Collapsed }; ///< 아이템을 든 표시를 보이거나 숨깁니다
        PROPERTY( DisplayName = "Wrong Way Visibility" )
        WidgetVisibility _wrongWayVisibility{ WidgetVisibility::Collapsed }; ///< 역주행 경고를 보이거나 숨깁니다
        PROPERTY( DisplayName = "Finish Visibility" )
        WidgetVisibility _finishVisibility{ WidgetVisibility::Collapsed }; ///< 결승 표시를 보이거나 숨깁니다
    };

    /**
     * @class KartRaceViewComponent
     * @brief `Move` 축의 앞뒤는 페달, 좌우는 조향이고, 드리프트 · 부스트 · 아이템 · 점프 액션을 더해 한 프레임의 운전 입력으로 디렉터에 넘깁니다.
     */
    REFLECT( Category = "KartRacing", DisplayName = "Kart Race View", Tooltip = "Client side of a kart race: drives the player kart from input, shows the track, karts and items and fills the HUD" )
    class KartRaceViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kTrackThickness    = 0.1f;  ///< 트랙 조각의 두께(m) — 윗면이 길 높이에 온다
        static constexpr float32 kPieceOverlap      = 1.05f; ///< 조각을 이만큼 길게 해 굽은 길의 틈을 메운다
        static constexpr float32 kFinishLength      = 1.0f;  ///< 결승선 띠의 길이(m)
        static constexpr float32 kFinishLift        = 0.06f; ///< 결승선 띠를 길 위로 띄우는 높이(m)
        static constexpr float32 kItemLift          = 0.8f;  ///< 아이템을 길 위로 띄우는 높이(m)
        static constexpr float32 kHoverLift         = 0.6f;  ///< 반중력 구간에서 차를 띄워 보이는 높이(m)
        static constexpr float32 kSpeedDisplayScale = 3.6f;  ///< m/s → km/h
        static constexpr float32 kBalloonLift       = 2.0f;  ///< 풍선을 차 위로 띄우는 높이(m)
        static constexpr float32 kBalloonSpacing    = 0.6f;  ///< 풍선 사이(m)
        static constexpr float32 kCoinScale         = 0.5f;
        static constexpr float32 kGuardGap          = 1.5f; ///< 끄는 아이템이 차 뒤에 떨어진 거리(m)
        static constexpr float32 kBalloonScale      = 0.4f; ///< 아이템 프리팹을 줄인 풍선 크기

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit KartRaceViewComponent( GameObject& owner );
        ~KartRaceViewComponent() override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 명령으로 내고 모습과 HUD 를 맞춥니다. */
        void updateView( GameObjectManager& manager, KartGameModeComponent& director );
        /** @brief 이번 프레임의 운전 입력을 디렉터에 냅니다. */
        void submitInput( const GameModeInput& input, KartGameModeComponent& director ) const;
        /** @brief 트랙 조각 · 결승선을 보입니다. */
        void showTrack( GameObjectManager& manager, const KartGameModeComponent& director );
        /** @brief 차 · 아이템 상자 · 날아가는 아이템을 지금 자리에 보입니다. */
        void showRace( GameObjectManager& manager, const KartGameModeComponent& director );
        /** @brief HUD 뷰모델을 채웁니다. HUD 가 없는 씬이면 값만 듭니다. */
        void updateHUD( const KartGameModeComponent& director );

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action: up/down pedal, left/right steering (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Drift Action", Tooltip = "InputMap action held to drift (required)" )
        hashed_string _driftAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Boost Action", Tooltip = "InputMap action that fires a nitro (required)" )
        hashed_string _boostAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Item Action", Tooltip = "InputMap action that uses the held item (required)" )
        hashed_string _itemAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Jump Action", Tooltip = "InputMap action that hops the kart (required)" )
        hashed_string _jumpAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Guard Action", Tooltip = "InputMap action held to trail the item behind the kart (required)" )
        hashed_string _guardAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Knockout Action", Tooltip = "InputMap action that turns this race into a knockout race before the start (required)" )
        hashed_string _knockoutAction{};
        PROPERTY( Category = "View", DisplayName = "Track Prefab", Required, Tooltip = "Unit piece stretched along the track and across the finish line" )
        AssetRef<PrefabAsset> _trackPrefab{};
        PROPERTY( Category = "View", DisplayName = "Kart Prefab", Required )
        AssetRef<PrefabAsset> _kartPrefab{};
        PROPERTY( Category = "View", DisplayName = "Item Prefab", Required, Tooltip = "Item boxes and flying items" )
        AssetRef<PrefabAsset> _itemPrefab{};
        PROPERTY( Required, Category = "View", DisplayName = "Player Color" )
        SRGBColor _playerColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Opponent Color" )
        SRGBColor _opponentColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Ghost Color", Tooltip = "The kart that replays the best saved run of this track" )
        SRGBColor _ghostColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Track Color" )
        SRGBColor _trackColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Finish Color" )
        SRGBColor _finishColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Item Color" )
        SRGBColor _itemColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Anti Gravity Color", Tooltip = "Track pieces inside an anti-gravity zone" )
        SRGBColor _antiGravityColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Water Color", Tooltip = "Track pieces inside an underwater zone" )
        SRGBColor _waterColor{};

        PROPERTY( NoSave )
        PrefabViewPool _trackViews;
        PROPERTY( NoSave )
        PrefabViewPool _kartViews;
        PROPERTY( NoSave )
        PrefabViewPool _itemViews;
        PROPERTY( NoSave )
        IdentityToken _trackRevision; ///< 조각 목록을 만든 때의 `KartTrack::getRevision` — 같으면 접선 · 길이 · 방향을 다시 풀지 않는다
        PROPERTY( NoSave )
        vector<float4> _listPiecePose; ///< 조각마다 (가운데 x, y, z, 방향). 마지막 칸이 결승선 띠다
        PROPERTY( NoSave )
        vector<float32> _listPieceLength; ///< 조각마다 보일 길이(m)
    };

    KartRaceViewComponent::KartRaceViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&KartRaceViewComponent::updateView, &KartRaceViewComponent::submitInput>( GameModeInputUser::EachLocal ) )
        , _trackViews{ *this }
        , _kartViews{ *this }
        , _itemViews{ *this }
        , _trackRevision{}
        , _listPiecePose{}
        , _listPieceLength{}
    {
    }

    KartRaceViewComponent::~KartRaceViewComponent() = default;

    void KartRaceViewComponent::updateView( GameObjectManager& manager, KartGameModeComponent& director )
    {
        dispatchInput( manager, director );
        drawFrame( std::tie( _trackViews ), manager, &KartRaceViewComponent::showTrack, manager, director );
        drawFrame( std::tie( _kartViews, _itemViews ), manager, &KartRaceViewComponent::showRace, manager, director );
        updateHUD( director );
    }

    void KartRaceViewComponent::submitInput( const GameModeInput& input, KartGameModeComponent& director ) const
    {
        const float2   axis = input.getVector2D( _moveAction );
        KartRacerInput driver;
        driver._vehicle._throttle      = axis._y;
        driver._vehicle._steer         = axis._x;
        driver._vehicle._bDriftHeld    = input.isActionDown( _driftAction ) ? SW_TRUE : SW_FALSE;
        driver._vehicle._bBoostPressed = input.wasActionTriggered( _boostAction ) ? SW_TRUE : SW_FALSE;
        driver._vehicle._bJumpPressed  = input.wasActionTriggered( _jumpAction ) ? SW_TRUE : SW_FALSE;
        driver._bUseItem               = input.wasActionTriggered( _itemAction ) ? SW_TRUE : SW_FALSE;
        driver._bGuardItem             = input.isActionDown( _guardAction ) ? SW_TRUE : SW_FALSE;
        (void)director.submitDriverInput( static_cast<int32>( input.getLocalUser() ), driver ); // 몰지 않는 사용자(사람 수 밖)는 거절된다
        if ( input.wasActionTriggered( _knockoutAction ) )
            (void)director.chooseKnockout(); // 출발 뒤 · 배틀의 누름은 버린다
    }

    void KartRaceViewComponent::showTrack( GameObjectManager& manager, const KartGameModeComponent& director )
    {
        const KartTrack& track = director.getTrack();
        // 조각 목록은 길이 바뀔 때만 다시 푼다. show 는 프레임마다 부른다(색 걸기 계약: MaterialTintCache::apply).
        if ( _listPiecePose.empty() || _trackRevision != track.getRevision() )
        {
            const vector<SplinePath::TablePoint>& listNode = track.getSpline().getTablePoints();
            _listPiecePose.clear();
            _listPieceLength.clear();
            for ( size_t nodeIndex = 0; nodeIndex < listNode.size(); ++nodeIndex )
            {
                const float3& from   = listNode[nodeIndex]._position;
                const float3& to     = listNode[( nodeIndex + 1 ) % listNode.size()]._position;
                const float3  delta  = to - from;
                const float32 length = delta.getLength();
                if ( length <= MathUtil::kEpsilon )
                    continue;
                const float3 center = ( from + to ) * 0.5f;
                _listPiecePose.push_back( float4{ center._x, center._y - kTrackThickness * 0.5f, center._z, OrientationUtil::computeYaw( delta ) } );
                _listPieceLength.push_back( length * kPieceOverlap );
            }
            const KartTrack::Frame finish = track.sample( 0.0f );
            _listPiecePose.push_back( float4{ finish._position._x, finish._position._y + kFinishLift - kTrackThickness * 0.5f, finish._position._z, OrientationUtil::computeYaw( finish._tangent ) } );
            _listPieceLength.push_back( kFinishLength );
            _trackRevision = track.getRevision();
        }
        const size_t pieceCount = director.isRoadDrawnByScene() ? 0 : _listPiecePose.size() - 1; // 씬의 길 메시가 그리면 결승선만 세운다
        for ( size_t pieceIndex = 0; pieceIndex < pieceCount; ++pieceIndex )
        {
            const float4&    pose = _listPiecePose[pieceIndex];
            const float3     center{ pose._x, pose._y, pose._z };
            const SRGBColor& color = track.findZoneAt( center, KartZoneType::AntiGravity ) != nullptr ? _antiGravityColor
                                   : track.findZoneAt( center, KartZoneType::Water ) != nullptr       ? _waterColor
                                                                                                      : _trackColor;
            if ( _trackViews.show( manager, _trackPrefab, AbsolutePosition{ center },
                                   float3{ track.getWidth(), kTrackThickness, _listPieceLength[pieceIndex] }, pose._w, color ) == false )
                return; // 까닭은 묶음이 남겼다
        }
        const float4& finishPose = _listPiecePose.back();
        (void)_trackViews.show( manager, _trackPrefab, AbsolutePosition{
                                                           float3{ finishPose._x, finishPose._y, finishPose._z }
        },
                                float3{ track.getWidth(), kTrackThickness, _listPieceLength.back() }, finishPose._w, _finishColor );
    }

    void KartRaceViewComponent::showRace( GameObjectManager& manager, const KartGameModeComponent& director )
    {
        const KartRace& race = director.getRace();
        const float3    unitScale{ 1.0f, 1.0f, 1.0f };
        for ( int32 racer = 0; racer < race.getRacerCount(); ++racer )
        {
            const bool   bPlayer = racer == KartGameModeComponent::kPlayerRacer;
            const bool   bHover  = director.getTrack().findZoneAt( race.findRacer( racer )->_motor.getPosition(), KartZoneType::AntiGravity ) != nullptr;
            const float3 lift{ 0.0f, bHover ? kHoverLift : 0.0f, 0.0f };
            (void)_kartViews.show( manager, _kartPrefab, director.getRacerPosition( racer ) + lift, unitScale, race.findRacer( racer )->_motor.getYaw(), bPlayer ? _playerColor : _opponentColor );
        }
        for ( int32 racer = 0; racer < race.getRacerCount(); ++racer )
        {
            const bool  bPlayer      = racer == KartGameModeComponent::kPlayerRacer;
            const int32 balloonCount = race.findRacer( racer )->_balloonCount;
            for ( int32 balloon = 0; balloon < balloonCount; ++balloon )
            {
                const float3 offset{ ( static_cast<float32>( balloon ) - static_cast<float32>( balloonCount - 1 ) * 0.5f ) * kBalloonSpacing, kBalloonLift, 0.0f };
                (void)_itemViews.show( manager, _itemPrefab, director.getRacerPosition( racer ) + offset, float3{ kBalloonScale, kBalloonScale, kBalloonScale }, 0.0f,
                                       bPlayer ? _playerColor : _opponentColor );
            }
        }
        const KinematicVehicleMotor* const pGhost = director.findGhostMotor();
        if ( pGhost != nullptr )
            (void)_kartViews.show( manager, _kartPrefab, AbsolutePosition{ pGhost->getPosition() }, unitScale, pGhost->getYaw(), _ghostColor );

        for ( int32 racer = 0; racer < race.getRacerCount(); ++racer )
        {
            const KartRace::Racer& kart = *race.findRacer( racer );
            if ( race.isGuarding( kart ) )
                (void)_itemViews.show( manager, _itemPrefab, director.getRacerPosition( racer ) + ( kart._motor.computeForward() * -kGuardGap + float3{ 0.0f, kItemLift, 0.0f } ), unitScale, 0.0f, _itemColor );
        }
        for ( const float3& coin : director.getTrack().getCoinPositions() )
        {
            (void)_itemViews.show( manager, _itemPrefab, AbsolutePosition{ coin } + float3{ 0.0f, kItemLift, 0.0f }, float3{ kCoinScale, kCoinScale, kCoinScale }, 0.0f, _finishColor );
        }
        const vector<float3>& listBox = director.getTrack().getItemBoxPositions();
        for ( size_t boxIndex = 0; boxIndex < listBox.size(); ++boxIndex )
        {
            if ( race.isItemBoxActive( static_cast<int32>( boxIndex ) ) )
                (void)_itemViews.show( manager, _itemPrefab, AbsolutePosition{ listBox[boxIndex] } + float3{ 0.0f, kItemLift, 0.0f }, unitScale, 0.0f, _itemColor );
        }
        for ( const ProjectileState& projectile : race.getProjectiles() )
        {
            (void)_itemViews.show( manager, _itemPrefab, AbsolutePosition{ projectile._position } + float3{ 0.0f, kItemLift, 0.0f }, unitScale, 0.0f, _opponentColor );
        }
    }

    void KartRaceViewComponent::updateHUD( const KartGameModeComponent& director )
    {
        KartHUDViewModel&            hud     = ensureHUDViewModel<KartHUDViewModel>();
        const KartRace&              race    = director.getRace();
        const KartRace::Racer* const pPlayer = race.findRacer( KartGameModeComponent::kPlayerRacer );
        if ( pPlayer == nullptr )
            return;
        hud.set( hud._place, pPlayer->_place );
        hud.set( hud._racerCount, race.getRacerCount() );
        hud.set( hud._lap, MathUtil::clamp( pPlayer->_lap, 1, director.getTrack().getLapCount() ) );
        hud.set( hud._lapCount, director.getTrack().getLapCount() );
        hud.set( hud._speed, static_cast<int32>( MathUtil::abs( pPlayer->_motor.getForwardSpeed() ) * kSpeedDisplayScale ) );
        hud.setCeil( hud._countdown, race.getCountdown() );
        hud.setShown( hud._countdownVisibility, race.getPhase() == MatchPhase::Warmup );
        hud.setShown( hud._itemVisibility, pPlayer->_itemID.empty() == false );
        hud.setShown( hud._wrongWayVisibility, pPlayer->_bWrongWay == SW_TRUE );
        hud.setShown( hud._finishVisibility, pPlayer->_finishPlace > 0 );
    }
} // namespace sw

#include "KartRaceViewComponent.cpp.gen.inl"
