#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Platform/Input/Devices/MicrophoneDevice.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewBatch.h"
#include "Game/Framework/Client/View/RunHUDViewModel.h"
#include "Game/Framework/Client/View/VoicePlayback.h"
#include "Game/Framework/Kits/Genre/Casual/HiddenRole/Component/HiddenRoleGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Casual/HiddenRole/Component/HiddenRoleNetSessionComponent.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/Network/VoiceCodec.h"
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
        static constexpr float32 kPickThreshold  = 0.5f; ///< 축이 이보다 기울어야 한 자리 옮긴다
        static constexpr float32 kSpeechLevel    = 0.1f; ///< 마이크 RMS 가 이보다 크면 말하는 것이다
        static constexpr uint32  kHoldBlockCount = 4;    ///< 말이 끊긴 뒤에도 보내는 블록 수(200 ms, 말끝이 잘리지 않게)
        static constexpr float32 kWallHeight     = 1.0f; ///< 벽 높이(m)
        static constexpr float32 kMarkerSize     = 0.4f; ///< 임무 · 버튼 · 환풍구 표지 크기(m)
        static constexpr float32 kBodyHeight     = 0.3f; ///< 시신은 눕힌 높이로 보인다(m)
        static constexpr float32 kBodyWidth      = 0.6f; ///< 시신 폭(m)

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
        void closeMicrophone();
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
        PrefabViewBatch _playerViews;
        PROPERTY( Transient )
        PrefabViewBatch _blockViews;
        PROPERTY( Transient )
        unique_ptr<RunHUDViewModel> _hudViewModel; ///< HUD 가 보는 값(이 컴포넌트가 소유하고 HUD 는 빌려 쓴다)
        PROPERTY( Transient, ReadOnly, Watch = "HiddenRole.SelectedSlot", Tooltip = "Picked slot" )
        int32 _selectedSlot{ 0 };
        PROPERTY( Transient )
        HiddenRolePhase _shownPhase{ HiddenRolePhase::Lobby };
        PROPERTY( Transient )
        AxisStepEdge _pickEdge;
        PROPERTY( Transient )
        MicrophoneDevice _microphone; ///< 장치 핸들 — 다시 켜면 새로 연다
        PROPERTY( Transient )
        VoicePlayback _voicePlayback;
        PROPERTY( Transient )
        vector<int16> _listMicrophoneSample; ///< 블록이 차기 전의 표본(닫으면 비운다)
        PROPERTY( Transient )
        uint32 _holdBlockLeft;
    };

    HiddenRoleViewComponent::HiddenRoleViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&HiddenRoleViewComponent::updateView, &HiddenRoleViewComponent::submitInput>() )
        , _playerViews{}
        , _blockViews{}
        , _hudViewModel{}
        , _pickEdge{}
        , _microphone{}
        , _voicePlayback{}
        , _listMicrophoneSample{}
        , _holdBlockLeft{ 0 }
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
        _hudViewModel.reset(); // 지워지는 뷰모델은 HUD 가 스스로 뗀다
        closeMicrophone();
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
        if ( bTalking == false || ContentRulesComponent::canUseMicrophone( getOwner().getManager() ) == false )
        {
            closeMicrophone();
            return;
        }
        if ( _microphone.open() == false )
            return;
        const bool bSpeech = _microphone.pollLevel( &_listMicrophoneSample ) >= kSpeechLevel;
        size_t     start   = 0;
        for ( ; _listMicrophoneSample.size() - start >= SeatSessionMessage::kVoiceBlockSamples; start += SeatSessionMessage::kVoiceBlockSamples )
        {
            if ( bSpeech )
                _holdBlockLeft = kHoldBlockCount;
            else if ( _holdBlockLeft == 0 )
                continue;
            else
                --_holdBlockLeft;
            if ( pSession == nullptr )
            {
                director.speak();
                continue;
            }
            vector<uint8> block( SeatSessionMessage::kVoiceBlockSamples );
            for ( uint32 index = 0; index < SeatSessionMessage::kVoiceBlockSamples; ++index )
            {
                block[index] = VoiceCodec::encode( _listMicrophoneSample[start + index] );
            }
            pSession->submitVoice( block );
        }
        _listMicrophoneSample.erase( _listMicrophoneSample.begin(), _listMicrophoneSample.begin() + static_cast<ptrdiff_t>( start ) );
    }

    void HiddenRoleViewComponent::closeMicrophone()
    {
        _microphone.close();
        _listMicrophoneSample.clear();
        _holdBlockLeft = 0;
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
                SRGBColor color = bSelf ? _localColor : _otherColor;
                if ( bPicked )
                    color = _pickedColor;
                (void)_playerViews.show( manager, _playerPrefab, AbsolutePosition{
                                                                     float3{ player._position._x, 0.0f, player._position._y }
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
        static constexpr const utf8* kArrRoleName[] = { "Random", "Crew", "Sheriff", "Impostor", "Vulture" };
        RunHUDViewModel&             hud            = ensureHUDViewModel( _hudViewModel );
        const HiddenRoleRound&       round          = director.getRound();
        StringBuilder                status;
        StringBuilder                choice;
        if ( round.getPhase() == HiddenRolePhase::Lobby )
        {
            status.append( "Pick a role" );
            choice.append( kArrRoleName[MathUtil::clamp( _selectedSlot, 0, static_cast<int32>( HiddenRoleRole::Vulture ) )] );
        }
        else
        {
            const HiddenRolePlayer& local = round.getPlayers()[static_cast<size_t>( director.getLocalSeat() )];
            status.append( kArrRoleName[static_cast<int32>( local._role )] ).append( "  TASKS " ).append( round.getTaskDoneCount() ).append( '/' ).append( round.getTaskTotalCount() );
            status.append( "  ALIVE " ).append( round.getAliveCount() );
            if ( local._bAlive == false )
                status.append( "  GHOST" );
            if ( round.isLightsOut() )
                status.append( "  LIGHTS OUT" );
            if ( round.getPhase() == HiddenRolePhase::Meeting )
            {
                choice.append( round.isVotingOpen() ? "Vote: " : "Discuss: " );
                if ( _selectedSlot == 0 )
                    choice.append( "skip" );
                else
                    choice.append( "P" ).append( findPickedSeat( director ) );
            }
        }
        hud.setLines( status.toString(), choice.toString(), director.describeEvent() );
    }
} // namespace sw

#include "HiddenRoleViewComponent.cpp.gen.inl"
