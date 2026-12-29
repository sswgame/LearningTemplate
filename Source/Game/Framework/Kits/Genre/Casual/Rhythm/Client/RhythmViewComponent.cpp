#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Audio/Interface/AudioPlayableAsset.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Kits/Genre/Casual/Rhythm/Component/RhythmGameModeComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchHUDViewModel.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class RhythmGameModeComponent;
    class RhythmHUDViewModel;
    struct AudioMusicAsset;

    /**
     * @class RhythmHUDViewModel
     * @brief 리듬 HUD 의 뷰모델입니다. `RhythmViewComponent` 가 소유하고 `IHUDViewModelBinder` 로 HUD 화면에 겁니다.
     * @details `set` 은 값이 같으면 알리지 않으므로 매 프레임 넣어도 바인딩은 바뀐 칸만 씁니다. 게임 스레드만.
     */
    REFLECT( DisplayName = "Rhythm HUD View Model" )
    class RhythmHUDViewModel : public MatchHUDViewModel
    {
    public:
        REFLECT_BODY( Override );

        PROPERTY( DisplayName = "Score" )
        int32 _score{ 0 }; ///< 점수입니다
        PROPERTY( DisplayName = "Combo" )
        int32 _combo{ 0 }; ///< 지금 콤보입니다
        PROPERTY( DisplayName = "Accuracy" )
        int32 _accuracy{ 0 }; ///< 정확도입니다(%)
        PROPERTY( DisplayName = "Life Ratio", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _lifeRatio{ 0.0f }; ///< 남은 라이프 비율(0..1, 막대)입니다
    };

    /**
     * @class RhythmViewComponent
     * @brief 레인마다 액션 하나 — 누르기 시작한 프레임에 누름, 뗀 프레임에 뗌을 디렉터에 넘깁니다.
     */
    REFLECT( Category = "Rhythm", DisplayName = "Rhythm View", Tooltip = "Client side of a rhythm song: plays the music and hands its segment clock over, presses lanes from input, shows the notes and fills the HUD" )
    class RhythmViewComponent : public GameModeViewComponent
    {
    private:
        static constexpr float32 kLaneThickness = 0.05f; ///< 레인 바닥의 두께(m)
        static constexpr float32 kNoteHeight    = 0.15f; ///< 노트의 두께(m)
        static constexpr float32 kNoteLength    = 0.35f; ///< 보통 노트의 길이(m)
        static constexpr float32 kNoteGap       = 0.9f;  ///< 노트 폭이 레인 폭에서 차지하는 비율
        static constexpr float32 kLineLength    = 0.15f; ///< 판정선의 길이(m)
        static constexpr float32 kBarLength     = 0.05f; ///< 마디선의 길이(m)

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit RhythmViewComponent( GameObject& owner );
        ~RhythmViewComponent() override;

        /** @brief 레인 액션이 비었으면 오류를 남깁니다(폴백 없음). 틱 그룹은 뷰와 같은 `PostUpdate` 입니다. */
        void onBeginPlay() override;

    protected:
        /** @brief 플레이가 끝날 때 음악을 멈추고, 세운 모습을 지우고, HUD 에서 뷰모델을 뗍니다. */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 음악의 단계입니다. */
        ENUM()
        enum class MusicPhase : uint8
        {
            Idle = 0, ///< 아직 틀지 않았다
            Stopping, ///< 앞 음악이 멈추기를 기다린다
            Playing,  ///< 이 곡을 틀었다
            Refused,  ///< 틀지 못했다 — 다시 해 보지 않는다(오류는 남겼다)
        };

        /** @brief 틱 뒤 게임 스레드: 음악 시계를 넘기고 입력을 명령으로 내고 모습과 HUD 를 맞춥니다. */
        void updateView( GameObjectManager& manager, RhythmGameModeComponent& director );
        /** @brief 음악을 틀고 그 시각을 디렉터에 넘깁니다. 멈춘 프레임의 시간은 건너뜁니다. */
        void updateMusic( RhythmGameModeComponent& director );
        /** @brief 이번 프레임의 레인 누름 · 뗌을 디렉터에 냅니다. */
        void submitInput( const GameModeInput& input, RhythmGameModeComponent& director );
        /** @brief 레인 · 판정선 · 마디선 · 다가오는 노트를 보입니다. */
        void showNotes( GameObjectManager& manager, const RhythmGameModeComponent& director );
        /** @brief HUD 뷰모델을 채웁니다. HUD 가 없는 씬이면 값만 듭니다. */
        void updateHUD( const RhythmGameModeComponent& director );

    private:
        PROPERTY( Category = "Song", DisplayName = "Music", Required, Tooltip = "Adaptive music (*.music.xml) whose start segment is the song" )
        AssetRef<AudioMusicAsset> _music{};
        PROPERTY( Required, Category = "Input", DisplayName = "Lane Actions", Tooltip = "InputMap action of each lane, left to right (one per chart lane)" )
        vector<hashed_string> _listLaneAction{};
        PROPERTY( Category = "View", DisplayName = "Note Prefab", Required, Tooltip = "Unit piece used for lanes, the judge line and notes" )
        AssetRef<PrefabAsset> _notePrefab{};
        PROPERTY( Category = "View", DisplayName = "Lane Width", Min = 0.1, Units = m )
        float32 _laneWidth{ 1.0f };
        PROPERTY( Category = "View", DisplayName = "Hi Speed", Tooltip = "Distance a note travels in one second", Min = 0.1, Units = "m/s" )
        float32 _hiSpeed{ 8.0f };
        PROPERTY( Category = "View", DisplayName = "View Length", Tooltip = "Notes within this distance of the judge line are shown", Min = 1.0, Units = m )
        float32 _viewLength{ 16.0f };
        PROPERTY( Required, Category = "View", DisplayName = "Lane Color" )
        SRGBColor _laneColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Bar Color", Tooltip = "Measure lines across the lanes" )
        SRGBColor _barColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Held Color" )
        SRGBColor _heldColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Note Color" )
        SRGBColor _noteColor{};

        PROPERTY( NoSave )
        PrefabViewPool _laneViews;
        PROPERTY( NoSave )
        PrefabViewPool _noteViews;
        PROPERTY( NoSave )
        vector<uint8> _listLaneHeld; ///< 레인마다 지난 프레임에 눌려 있었는가
        PROPERTY( NoSave )
        vector<float32> _listBarBeat; ///< 채보 끝까지 마디선의 박(`RhythmChart::fillMeasureLineBeats`) — 곡을 열 때 한 번 채운다
        PROPERTY( NoSave )
        uint32 _firstBarIndex; ///< `_listBarBeat` 에서 판정선 아래로 지나지 않은 첫 마디선 — 지난 선을 프레임마다 다시 계산하지 않는다
        PROPERTY( NoSave )
        uint32 _firstNoteIndex; ///< 채보 노트에서 판정선 아래로 모두 지나지 않은 첫 노트(`_firstBarIndex` 와 같은 까닭)
        PROPERTY( NoSave )
        float32 _lastShownTime; ///< 지난 프레임에 보인 곡 시각 — 시각이 뒤로 가면(되살림) 두 위치를 처음으로 되돌린다
        PROPERTY( NoSave )
        float32 _musicStart; ///< 음악을 튼 때의 곡 시각(초) — 되살린 판은 그 자리부터 흐른다
        PROPERTY( NoSave )
        MusicPhase _musicPhase; ///< 음악의 단계
        PROPERTY( NoSave )
        uint8                  _bMusicPaused : 1; ///< 게임이 멈춰 음악을 멈춰 두었다
        [[maybe_unused]] uint8 _reserved     : 7;
    };

    RhythmViewComponent::RhythmViewComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&RhythmViewComponent::updateView, &RhythmViewComponent::submitInput>() )
        , _laneViews{ *this }
        , _noteViews{ *this }
        , _listLaneHeld{}
        , _listBarBeat{}
        , _firstBarIndex{ 0 }
        , _firstNoteIndex{ 0 }
        , _lastShownTime{ MathUtil::kMinFloat }
        , _musicStart{ 0.0f }
        , _musicPhase{ MusicPhase::Idle }
        , _bMusicPaused{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    RhythmViewComponent::~RhythmViewComponent() = default;

    void RhythmViewComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        _listLaneHeld.assign( _listLaneAction.size(), SW_FALSE );
        _listBarBeat.clear();
        _firstBarIndex  = 0;
        _firstNoteIndex = 0;
        _lastShownTime  = MathUtil::kMinFloat;
        _musicPhase     = MusicPhase::Idle;
    }

    void RhythmViewComponent::destroyViews( GameObjectManager& /*manager*/ )
    {
        if ( _musicPhase == MusicPhase::Playing )
            GameSound::stopMusic();
        _musicPhase = MusicPhase::Idle;
    }

    void RhythmViewComponent::updateView( GameObjectManager& manager, RhythmGameModeComponent& director )
    {
        updateMusic( director );
        dispatchInput( manager, director );
        drawFrame( manager, &RhythmViewComponent::showNotes, manager, director );
        updateHUD( director );
    }

    void RhythmViewComponent::updateMusic( RhythmGameModeComponent& director )
    {
        const optional<float32> musicSeconds = GameSound::findMusicSeconds();
        switch ( _musicPhase )
        {
            case MusicPhase::Idle:
            {
                GameSound::stopMusic();
                _musicPhase = MusicPhase::Stopping;
                return;
            }
            case MusicPhase::Stopping:
            {
                // 앞 음악의 위치를 이 곡의 시각으로 읽으면 노트가 한꺼번에 지나간다 — 멈춘 것을 본 뒤에 튼다.
                if ( musicSeconds.has_value() )
                    return;
                const bool bPlaying = GameSound::playAdaptiveMusic( _music.getAssetID() );
                if ( bPlaying == false )
                    SW_LOG_ERROR_ID( "Rhythm.MusicNotPlaying", "Rhythm view: the music '%#' could not be played - the song does not advance", _music.c_str() );
                _musicPhase   = bPlaying ? MusicPhase::Playing : MusicPhase::Refused;
                _musicStart   = director.getMusicTime();
                _bMusicPaused = SW_FALSE;
                return;
            }
            case MusicPhase::Playing:
            {
                if ( ( _bMusicPaused == SW_TRUE ) == isTimeRunning() ) // 시간이 멈추거나 다시 흐르기 시작한 프레임이다
                {
                    _bMusicPaused = isTimeRunning() ? SW_FALSE : SW_TRUE;
                    GameSound::setMusicPaused( _bMusicPaused == SW_TRUE );
                }
                if ( musicSeconds.has_value() == false || director.getClock() != RhythmClock::Music )
                    return;                                                    // 오디오 스레드가 아직 시작하지 않았거나, 시뮬레이션 시계의 판이다
                (void)director.submitMusicTime( _musicStart + *musicSeconds ); // 끝난 판은 받지 않는다 — 할 일이 없다
                return;
            }
            case MusicPhase::Refused:
            {
                return;
            }
        }
    }

    void RhythmViewComponent::submitInput( const GameModeInput& input, RhythmGameModeComponent& director )
    {
        for ( size_t laneIndex = 0; laneIndex < _listLaneAction.size(); ++laneIndex )
        {
            const uint8 bHeld = input.isActionDown( _listLaneAction[laneIndex] ) ? SW_TRUE : SW_FALSE;
            if ( bHeld == _listLaneHeld[laneIndex] )
                continue;
            _listLaneHeld[laneIndex] = bHeld;
            // 채보에 없는 레인은 디렉터가 거절한다 — 액션이 레인보다 많은 씬에서 남는 키다.
            if ( bHeld == SW_TRUE )
                (void)director.pressLane( static_cast<int32>( laneIndex ) );
            else
                (void)director.releaseLane( static_cast<int32>( laneIndex ) );
        }
    }

    void RhythmViewComponent::showNotes( GameObjectManager& manager, const RhythmGameModeComponent& director )
    {
        const RhythmChart* const pChart    = director.findChart(); // 열린 판은 채보가 있다
        const int32              laneCount = pChart->getLaneCount();
        const float32            firstX    = -0.5f * _laneWidth * static_cast<float32>( laneCount - 1 );
        const RhythmPlaySession& session   = director.getSession();
        const float32            now       = director.getMusicTime();
        if ( _listBarBeat.empty() )
            pChart->fillMeasureLineBeats( pChart->convertSecondsToBeat( pChart->getEndTime() ), _listBarBeat );
        // 박 순서가 곧 시각 순서라 지나간 앞쪽은 다시 지나지 않는다. 시각이 뒤로 가면 처음부터 다시 본다.
        if ( now < _lastShownTime )
        {
            _firstBarIndex  = 0;
            _firstNoteIndex = 0;
        }
        _lastShownTime = now;
        for ( int32 lane = 0; lane < laneCount; ++lane )
        {
            const bool    bHeld = static_cast<size_t>( lane ) < _listLaneHeld.size() && _listLaneHeld[static_cast<size_t>( lane )] == SW_TRUE;
            const float32 x     = firstX + _laneWidth * static_cast<float32>( lane );
            (void)_laneViews.show( manager, _notePrefab, AbsolutePosition{
                                                             float3{ x, -kLaneThickness, _viewLength * 0.5f }
            },
                                   float3{ _laneWidth * kNoteGap, kLaneThickness, _viewLength }, 0.0f, bHeld ? _heldColor : _laneColor );
        }
        (void)_laneViews.show( manager, _notePrefab, AbsolutePosition{
                                                         float3{ 0.0f, 0.0f, 0.0f }
        },
                               float3{ _laneWidth * static_cast<float32>( laneCount ), kLaneThickness, kLineLength }, 0.0f, _heldColor );
        // 마디선은 노트와 같은 자리 계산(`computeNoteY`)이다. 박 순서가 곧 시각 순서라 화면 위로 벗어난 첫 선에서 멈춘다.
        for ( size_t barIndex = _firstBarIndex; barIndex < _listBarBeat.size(); ++barIndex )
        {
            const float32 barZ = session.computeNoteY( _listBarBeat[barIndex], now, _hiSpeed );
            if ( barZ > _viewLength )
                break;
            if ( barZ < 0.0f )
            {
                _firstBarIndex = static_cast<uint32>( barIndex + 1 ); // 앞의 선이 모두 지났다면 다음 프레임은 여기서 시작한다
                continue;
            }
            (void)_laneViews.show( manager, _notePrefab, AbsolutePosition{
                                                             float3{ 0.0f, 0.0f, barZ }
            },
                                   float3{ _laneWidth * static_cast<float32>( laneCount ), kLaneThickness, kBarLength }, 0.0f, _barColor );
        }

        // 노트는 시각 순이라 화면 위로 벗어난 첫 노트에서 멈춘다. 지나간 노트는 판정선 아래로 잠깐 보이고 사라진다.
        // 자리는 판이 정한다(스크롤 방식 · 전역 오프셋을 판정과 같게 쓴다).
        const vector<RhythmNote>& listNote     = pChart->getNotes();
        bool                      bLeadingPast = true; // 앞에서부터 이어 지난 노트만 커서를 민다(긴 노트는 뒤 노트보다 늦게 지난다)
        for ( size_t noteIndex = _firstNoteIndex; noteIndex < listNote.size(); ++noteIndex )
        {
            const RhythmNote& note   = listNote[noteIndex];
            const float32     startZ = session.computeNoteY( note._beat, now, _hiSpeed );
            if ( startZ > _viewLength )
                break;
            const float32 endZ = note._bLong == SW_TRUE ? MathUtil::min( session.computeNoteY( note._endBeat, now, _hiSpeed ), _viewLength ) : startZ + kNoteLength;
            if ( endZ < 0.0f )
            {
                if ( bLeadingPast )
                    _firstNoteIndex = static_cast<uint32>( noteIndex + 1 );
                continue;
            }
            bLeadingPast        = false;
            const float32 fromZ = MathUtil::max( startZ, 0.0f );
            const float32 x     = firstX + _laneWidth * static_cast<float32>( note._lane );
            (void)_noteViews.show( manager, _notePrefab, AbsolutePosition{
                                                             float3{ x, kNoteHeight * 0.5f, ( fromZ + endZ ) * 0.5f }
            },
                                   float3{ _laneWidth * kNoteGap, kNoteHeight, MathUtil::max( endZ - fromZ, kLineLength ) }, 0.0f, _noteColor );
        }
    }

    void RhythmViewComponent::updateHUD( const RhythmGameModeComponent& director )
    {
        RhythmHUDViewModel&      hud     = ensureHUDViewModel<RhythmHUDViewModel>();
        const RhythmPlaySession& session = director.getSession();
        hud.set( hud._score, director.getScore() );
        hud.set( hud._combo, session.getCombo() );
        hud.set( hud._accuracy, static_cast<int32>( session.computeAccuracy() ) );
        hud.setRatio( hud._lifeRatio, session.getLife() / director.getMaxLife() );
    }
} // namespace sw

#include "RhythmViewComponent.cpp.gen.inl"
