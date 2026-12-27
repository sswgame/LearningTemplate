#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Client/View/VoiceCapture.h"
#include "Game/Framework/Client/View/VoicePlayback.h"
#include "Game/Framework/Kits/Genre/Casual/HiddenRole/Component/HiddenRoleGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Casual/HiddenRole/Component/HiddenRoleNetSessionComponent.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

namespace sw
{
    /**
     * @class HiddenRoleViewComponent
     * @brief 숨은 역할 판의 클라이언트 — 시야 안의 사람 · 시신 · 벽 · 임무 자리를 세우고, 걸음 · 처치 · 투표와 마이크 말을 디렉터에 넘깁니다.
     * @details 다른 파일이 이름을 부르지 않아 헤더 없이 이 .cpp 에 둔다. 마이크가 잡은 말은 50 ms 블록으로 세션에 넘겨 들리는 사람에게만 가고, 저장하지 않는다.
     */
    REFLECT( Category = "HiddenRole", DisplayName = "Hidden Role View", Tooltip = "Client side of a hidden role round: shows what the local player can see, sends movement and votes, captures microphone speech and plays the proximity voice the local player hears" )
    class HiddenRoleViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kPickThreshold = 0.5f; ///< 축이 이보다 기울어야 한 자리 옮긴다
        static constexpr float32 kWallHeight    = 1.0f; ///< 벽 높이(m)
        static constexpr float32 kMarkerSize    = 0.4f; ///< 임무 · 버튼 · 환풍구 표지 크기(m)
        static constexpr float32 kBodyHeight    = 0.3f; ///< 시신은 눕힌 높이로 보인다(m)
        static constexpr float32 kBodyWidth     = 0.6f; ///< 시신 폭(m)

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit HiddenRoleViewComponent( GameObject& owner );
        ~HiddenRoleViewComponent() override;

        void onBeginPlay() override;

    protected:
        void destroyViews( GameObjectManager& manager ) override;

    private:
        void updateView( GameObjectManager& manager, HiddenRoleGameModeComponent& director );
        void submitInput( const GameModeInput& input, HiddenRoleGameModeComponent& director );
        void showRound( GameObjectManager& manager, const HiddenRoleGameModeComponent& director );
        void updateMicrophone( HiddenRoleGameModeComponent& director );
        void updateHUD( const HiddenRoleGameModeComponent& director );
        /** @brief 지금 단계에서 고를 수 있는 자리 수입니다(대기: 희망 역할, 회의: 건너뛰기 + 다른 사람). */
        static int32 findSlotCount( const HiddenRoleGameModeComponent& director );
        /** @brief 회의에서 고른 칸(1 부터)의 플레이어 번호입니다. 내 번호는 건너뜁니다. */
        int32 findPickedSeat( const HiddenRoleGameModeComponent& director ) const;

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action: walks, or steps the picked slot while choosing" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Use Action" )
        hashed_string _useAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Attack Action" )
        hashed_string _attackAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Sabotage Action" )
        hashed_string _sabotageAction{};
        PROPERTY( Category = "View", DisplayName = "Player Prefab", Required )
        AssetRef<PrefabAsset> _playerPrefab;
        PROPERTY( Category = "View", DisplayName = "Block Prefab", Required )
        AssetRef<PrefabAsset> _blockPrefab;
        PROPERTY( Required, Category = "View", DisplayName = "Local Color" )
        SRGBColor _localColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Other Color" )
        SRGBColor _otherColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Picked Color" )
        SRGBColor _pickedColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Body Color" )
        SRGBColor _bodyColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Wall Color" )
        SRGBColor _wallColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Task Color" )
        SRGBColor _taskColor{};

        PROPERTY( Transient )
        PrefabViewPool _playerViews;
        PROPERTY( Transient )
        PrefabViewPool _blockViews;
        PROPERTY( Transient, ReadOnly, Watch = "HiddenRole.SelectedSlot", Tooltip = "Picked slot" )
        int32 _selectedSlot{ 0 };
        PROPERTY( Transient )
        HiddenRolePhase _shownPhase{ HiddenRolePhase::Lobby };
        PROPERTY( Transient )
        AxisStepEdge _pickEdge;
        PROPERTY( Transient )
        VoiceCapture _voiceCapture; ///< 마이크 — 다시 켜면 새로 연다
        PROPERTY( Transient )
        VoicePlayback _voicePlayback;
    };

    HiddenRoleViewComponent::HiddenRoleViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&HiddenRoleViewComponent::updateView, &HiddenRoleViewComponent::submitInput>() )
        , _playerViews{}
        , _blockViews{}
        , _pickEdge{}
        , _voiceCapture{}
        , _voicePlayback{}
    {
    }

    HiddenRoleViewComponent::~HiddenRoleViewComponent() = default;

    void HiddenRoleViewComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        _selectedSlot = 0;
        _pickEdge.reset();
    }

    void HiddenRoleViewComponent::destroyViews( GameObjectManager& manager )
    {
        _playerViews.destroyAll( manager );
        _blockViews.destroyAll( manager );
        _voiceCapture.close();
        _voicePlayback.release();
    }

    int32 HiddenRoleViewComponent::findSlotCount( const HiddenRoleGameModeComponent& director )
    {
        const HiddenRolePhase phase = director.getRound().getPhase();
        if ( phase == HiddenRolePhase::Lobby )
            return static_cast<int32>( HiddenRoleRole::Vulture ) + 1;
        if ( phase == HiddenRolePhase::Meeting )
            return static_cast<int32>( director.getRound().getPlayers().size() ); // 0 은 건너뛰기, 그 뒤는 플레이어 번호(자기 빼고)
        return 0;
    }

    int32 HiddenRoleViewComponent::findPickedSeat( const HiddenRoleGameModeComponent& director ) const
    {
        return _selectedSlot > director.getLocalSeat() ? _selectedSlot : _selectedSlot - 1;
    }

    void HiddenRoleViewComponent::updateView( GameObjectManager& manager, HiddenRoleGameModeComponent& director )
    {
        dispatchInput( manager, director );
        updateMicrophone( director );
        if ( _shownPhase != director.getRound().getPhase() )
        {
            _shownPhase   = director.getRound().getPhase();
            _selectedSlot = 0; // 앞 단계에서 고른 자리를 이어 쓰지 않는다
        }
        _selectedSlot = MathUtil::clamp( _selectedSlot, 0, MathUtil::max( 0, findSlotCount( director ) - 1 ) );
        drawFrame( std::tie( _playerViews, _blockViews ), manager, &HiddenRoleViewComponent::showRound, manager, director );
        updateHUD( director );
    }

    void HiddenRoleViewComponent::updateMicrophone( HiddenRoleGameModeComponent& director )
    {
        const HiddenRolePhase          phase    = director.getRound().getPhase();
        const bool                     bTalking = phase == HiddenRolePhase::Playing || phase == HiddenRolePhase::Meeting;
        HiddenRoleNetSessionComponent* pSession = getOwner().getComponent<HiddenRoleNetSessionComponent>();
        if ( pSession != nullptr )
        {
            for ( const SeatVoiceBlock& block : pSession->takeHeard() )
            {
                _voicePlayback.push( block );
            }
        }
        _voicePlayback.update();
        vector<vector<uint8>> listPacket;
        _voiceCapture.update( getOwner().getManager(), bTalking, listPacket );
        for ( const vector<uint8>& packet : listPacket )
        {
            if ( pSession == nullptr )
                director.speak();
            else
                pSession->submitVoice( packet );
        }
    }

    void HiddenRoleViewComponent::submitInput( const GameModeInput& input, HiddenRoleGameModeComponent& director )
    {
        const float2          move     = input.getVector2D( _moveAction );
        const HiddenRolePhase phase    = director.getRound().getPhase();
        const bool            bUse     = input.wasActionTriggered( _useAction );
        const int32           fresh    = _pickEdge.consume( move._x, kPickThreshold );
        const bool            bPicking = phase == HiddenRolePhase::Lobby || phase == HiddenRolePhase::Meeting;
        director.setMoveInput( bPicking ? float2{} : move );
        if ( bPicking )
        {
            _selectedSlot = MathUtil::clamp( _selectedSlot + fresh, 0, MathUtil::max( 0, findSlotCount( director ) - 1 ) );
            if ( bUse == false )
                return;
            if ( phase == HiddenRolePhase::Lobby )
                (void)director.choose( static_cast<HiddenRoleRole>( _selectedSlot ) );
            else
                (void)director.vote( _selectedSlot == 0 ? HiddenRolePlayer::kSkip : findPickedSeat( director ) );
            return;
        }
        if ( bUse )
            (void)director.interact();
        if ( input.wasActionTriggered( _attackAction ) )
            (void)director.attack();
        if ( input.wasActionTriggered( _sabotageAction ) )
            (void)director.sabotage();
    }

    void HiddenRoleViewComponent::showRound( GameObjectManager& manager, const HiddenRoleGameModeComponent& director )
    {
        const HiddenRoleRound& round = director.getRound();
        const HiddenRoleRules& rules = director.getRules();
        for ( const HiddenRoleWall& wall : rules._listWall )
        {
            (void)_blockViews.show( manager, _blockPrefab, AbsolutePosition{
                                                               float3{ wall._center._x, 0.0f, wall._center._y }
            },
                                    float3{ 2.0f * wall._half._x, kWallHeight, 2.0f * wall._half._y }, 0.0f, _wallColor );
        }
        if ( round.getPlayers().empty() )
            return;
        const int32             localSeat   = director.getLocalSeat();
        const HiddenRolePlayer& local       = round.getPlayers()[static_cast<size_t>( localSeat )];
        const int32             playerCount = static_cast<int32>( round.getPlayers().size() );
        const bool              bMeeting    = round.getPhase() == HiddenRolePhase::Meeting;
        for ( int32 index = 0; index < playerCount; ++index )
        {
            const HiddenRolePlayer& player  = round.getPlayers()[static_cast<size_t>( index )];
            const bool              bSelf   = index == localSeat;
            const bool              bSeen   = bMeeting || bSelf || round.canSee( rules, localSeat, player._position );
            const bool              bShown  = player._bAlive || local._bAlive == false; // 유령은 유령만 본다
            const bool              bSlot   = bMeeting && index == findPickedSeat( director );
            const bool              bPicked = bSlot && bSelf == false;
            if ( bSeen && bShown )
            {
                const float2 position = director.computeShownPosition( index );
                SRGBColor    color    = bSelf ? _localColor : _otherColor;
                if ( bPicked )
                    color = _pickedColor;
                (void)_playerViews.show( manager, _playerPrefab, AbsolutePosition{
                                                                     float3{ position._x, 0.0f, position._y }
                },
                                         float3{ 1.0f, 1.0f, 1.0f }, 0.0f, color );
            }
            if ( player._bBody && round.canSee( rules, localSeat, player._bodyPosition ) )
            {
                (void)_blockViews.show( manager, _blockPrefab, AbsolutePosition{
                                                                   float3{ player._bodyPosition._x, 0.0f, player._bodyPosition._y }
                },
                                        float3{ 1.0f, kBodyHeight, kBodyWidth }, 0.0f, _bodyColor );
            }
        }
        const float3 markerScale{ kMarkerSize, kMarkerSize, kMarkerSize };
        for ( int32 task = 0; task < static_cast<int32>( rules._listTaskPosition.size() ); ++task )
        {
            if ( ( local._taskMask & ~local._doneMask & ( 1u << task ) ) == 0 )
                continue;
            const float2& site = rules._listTaskPosition[static_cast<size_t>( task )];
            (void)_blockViews.show( manager, _blockPrefab, AbsolutePosition{
                                                               float3{ site._x, 0.0f, site._y }
            },
                                    markerScale, 0.0f, _taskColor );
        }
        (void)_blockViews.show( manager, _blockPrefab, AbsolutePosition{
                                                           float3{ rules._buttonPosition._x, 0.0f, rules._buttonPosition._y }
        },
                                markerScale, 0.0f, _pickedColor );
        (void)_blockViews.show( manager, _blockPrefab, AbsolutePosition{
                                                           float3{ rules._lightPanelPosition._x, 0.0f, rules._lightPanelPosition._y }
        },
                                markerScale, 0.0f, _localColor );
        for ( const float2& vent : rules._listVentPosition )
        {
            (void)_blockViews.show( manager, _blockPrefab, AbsolutePosition{
                                                               float3{ vent._x, 0.0f, vent._y }
            },
                                    markerScale, 0.0f, _wallColor );
        }
    }

    void HiddenRoleViewComponent::updateHUD( const HiddenRoleGameModeComponent& director )
    {
        RunHUDViewModel&       hud   = ensureHUDViewModel<RunHUDViewModel>();
        const HiddenRoleRound& round = director.getRound();
        // 글은 현지화 키 · 메시지로 넣고 글 위젯이 그릴 때 푼다. 역할 이름은 열거자의 보일 글이다.
        vector<string> listStatus;
        string         choice;
        if ( round.getPhase() == HiddenRolePhase::Lobby )
        {
            listStatus.push_back( SW_LOCKEYREF( "HiddenRole", "PickRole" ) );
            choice = LocalizedText::makeEnumKey( static_cast<HiddenRoleRole>( MathUtil::clamp( _selectedSlot, 0, static_cast<int32>( HiddenRoleRole::Vulture ) ) ) );
        }
        else
        {
            const HiddenRolePlayer& local = round.getPlayers()[static_cast<size_t>( director.getLocalSeat() )];
            listStatus.push_back( SW_LOCALIZED_MESSAGE( "HiddenRole", "Status" )
                                      .addKey( "role", LocalizedText::makeEnumKey( local._role ) )
                                      .addInteger( "done", round.getTaskDoneCount() )
                                      .addInteger( "total", round.getTaskTotalCount() )
                                      .addInteger( "alive", round.getAliveCount() )
                                      .str() );
            if ( local._bAlive == false )
                listStatus.push_back( SW_LOCKEYREF( "HiddenRole", "Ghost" ) );
            if ( round.isLightsOut() )
                listStatus.push_back( SW_LOCKEYREF( "HiddenRole", "LightsOut" ) );
            if ( round.getPhase() == HiddenRolePhase::Meeting )
            {
                const bool bVoting = round.isVotingOpen();
                if ( _selectedSlot == 0 )
                    choice = bVoting ? SW_LOCKEYREF( "HiddenRole", "VoteSkip" ) : SW_LOCKEYREF( "HiddenRole", "DiscussSkip" );
                else
                    choice = ( bVoting ? SW_LOCALIZED_MESSAGE( "HiddenRole", "VoteSeat" ) : SW_LOCALIZED_MESSAGE( "HiddenRole", "DiscussSeat" ) ).addInteger( "seat", findPickedSeat( director ) ).str();
            }
        }
        hud.setLines( LocalizedMessage::join( "  ", listStatus ), choice, director.describeEvent() );
    }
} // namespace sw

#include "HiddenRoleViewComponent.cpp.gen.inl"
