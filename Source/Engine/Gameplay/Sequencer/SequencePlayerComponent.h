/**
 * @file SequencePlayerComponent.h
 * @brief SequenceAsset 을 재생하고, 씬의 바인딩 표로 묶은 대상 오브젝트에 클립 · 키 · 구간 동작 · 이벤트를 적용합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Gameplay/Sequencer/SequenceDiagnosticRegistry.h"
#include "Engine/Gameplay/Sequencer/SequencePlayback.h"
#include "Engine/Gameplay/Sequencer/SequencePlayer.h"
#include "Engine/Gameplay/Sequencer/SequenceTimelineUtil.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class SequenceAsset;
    class StateIO;

    /**
     * @brief 컷씬 동안 플레이어 움직임 정책입니다(언리얼 `FMovieSceneSequencePlaybackSettings` 의 `bDisableMovementInput` · `bDisableLookAtInput` 와 "플레이 가능한 컷씬").
     * @details 막기는 입력 맵 문맥으로 가른다 — 재생 동안 엔진 컷씬 레이어(`Cutscene`)를 플레이어 입력 맵 위에 올리고, `Blocked` 면 아래 레이어(이동 · 시선 · 공격)를 막는다.
     *          컷씬 레이어의 동작(건너뛰기 · 빨리감기)과 UI 맵(일시정지 · 메뉴 조작)은 막히지 않는다.
     */
    ENUM()
    enum class SequencePlayerMovement : int32
    {
        Free     = 0, /**< 막지 않는다. */
        Blocked  = 1, /**< 이동 · 시선 · 게임 동작 입력을 막는다(컷씬 레이어가 아래 레이어를 막는다). */
        Confined = 2, /**< 움직일 수 있되 `_confineTarget` 을 `_confineCenter` 둘레 `_confineRadius` 안에 둔다(넘으면 경계로 되돌린다). */
    };
    /** @brief 카메라 신호(컷 바뀜, 시네마틱 시작 · 끝, 대기 뷰, 흔들림) 하나를 냈을 때 부르는 델리게이트입니다. */
    SW_DECLARE_DELEGATE( void, OnSequenceCameraSignalDelegate, const SequenceCameraSignal& signal );
    /** @brief 재생이 정상으로 끝났을 때(끝 프레임 · `skipToEnd`) 부르는 델리게이트입니다(언리얼 `OnFinished`). `stop` 은 부르지 않는다. */
    using OnSequenceFinishedDelegate = Delegate<void()>;

    /**
     * @class SequencePlayerComponent
     * @brief 시퀀스 하나를 재생합니다. 시퀀스의 바인딩 id 마다 이 씬의 오브젝트를 `_listBinding` 으로 묶는다(유니티 PlayableDirector 의 바인딩, 언리얼 Level Sequence Actor 의 Binding Overrides).
     * @details 재생 계약: 시작할 때 재생에 필요한 바인딩이 모두 묶였는지 보고, 하나라도 비면 오류를 남기고 틀지 않는다(이름 찾기 폴백 없음).
     *          끝(반복이 아닐 때 진행 방향의 끝 프레임) · 끝으로 건너뛰기(`skipToEnd`) · `stop` · 씬 나감(`onEndPlay`) · 재생 중 다시 틀기(먼저 멈춘다) · 시퀀스 바꾸기는 모두 같은 끝내기(`endPlayback`)를 지난다 —
     *          덮던 컷이 있으면 시네마틱 끝을 알리고, 구간 동작(소리 · 애니메이션 덮어쓰기)을 나가고, 스폰을 지우고, 컷을 풀고, 시퀀스의 `_whenFinished` 가
     *          `RestoreState` 면 시작 전 상태로 되돌린다. 일시정지는 끝내기가 아니다.
     */
    REFLECT( Category = "Cinematics", DisplayName = "Sequence Player Component", Tooltip = "Plays a SequenceAsset timeline against the scene objects bound to its binding ids", Meta = "Icon=Sequence" )
    class SW_API SequencePlayerComponent : public Component
    {
    public:
        /** @brief 지난 이벤트 항목 하나입니다(`SequencePlayerComponent::registerSequenceEvent`). 항목은 알림 동안만 유효한 사본이고, 대상은 바인딩이 묶인 오브젝트입니다(없으면 무효). */
        struct FiredEvent
        {
            SequenceTrackItem _item{};
            GameObjectHandle  _target{};
        };
        /** @brief 이벤트 항목 하나를 지났을 때 부르는 델리게이트입니다. 항목은 알림 동안만 유효한 사본이고 대상은 그 바인딩의 오브젝트입니다. */
        SW_DECLARE_DELEGATE( void, OnSequenceEventDelegate, const FiredEvent& event );

        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;
        explicit SequencePlayerComponent( GameObject& owner );
        ~SequencePlayerComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;
        /** @brief 읽어 들인 `_sequencePath` 로 시퀀스를 다시 엽니다. 플레이 전(에디터)에도 Play 가 그 시퀀스를 돌립니다. */
        void onPostLoad() override;
        /** @brief `_sequencePath` 가 바뀌면 그 시퀀스를 다시 엽니다. */
        void onPropertyChanged( PropertyName propertyName ) override;

        /** @brief @p direction 의 처음(역방향이면 끝)에서 틉니다(언리얼 `Play` · `PlayReverse`). */
        FUNCTION( Category = "Playback", DisplayName = "Play", CallInEditor )
        void play( PlayDirection direction = PlayDirection::Forward );
        /**
         * @brief 재생을 @p seconds 만큼 바로 진행합니다 — 지나는 이벤트를 쏘고 묶인 오브젝트에 적용한다(게임 스레드, 틱 밖). 재생 중이 아니거나 0 이하면 할 일이 없다.
         * @details 늦게 닿은 시작(망 지연 · 재전송)이 흐른 시간을 따라잡는 자리다 — 점프(`playFromFrame`)와 달리 그 사이의 이벤트를 잃지 않는다.
         */
        void advance( float32 seconds );
        FUNCTION( Category = "Playback", DisplayName = "Stop", CallInEditor )
        void stop();
        FUNCTION( Category = "Playback", DisplayName = "Pause", CallInEditor )
        void pause();
        FUNCTION( Category = "Playback", DisplayName = "Resume", CallInEditor )
        void resume();
        /**
         * @brief 진행 방향의 끝 프레임으로 점프해 그 상태를 적용하고 정상 끝으로 끝냅니다(언리얼 `GoToEndAndStop`). 사이의 이벤트는 쏘지 않는다(점프).
         * @details 덮던 컷이 있으면 시네마틱 끝(Blend Out)을 알려 게임 카메라로 돌아온다. 재생 중이 아니면 아무것도 하지 않고 false 입니다.
         */
        FUNCTION( Category = "Playback", DisplayName = "Skip To End", CallInEditor )
        bool skipToEnd();
        /**
         * @brief 로컬 건너뛰기 입력(`Cutscene.Skip`)과 같은 길입니다. 로컬 재생이면 `skipToEnd` 이고, 원격 재생(`playRemote`)이면 요청만 남긴다(`consumeSkipRequest`).
         * @details 재생 중이 아니면 false 입니다. 원격 재생은 서버가 끝을 보내야 끝난다. 한쪽만 끝 상태를 적용하면 서버 · 다른 클라이언트와 상태가 갈린다.
         */
        bool requestSkip();
        /**
         * @brief 서버가 쥐는 재생으로 @p frame 부터 틉니다(복제 클라이언트가 서버의 시작을 받은 자리). 틀지 못했으면(바인딩 · 설정 결함) false 입니다.
         * @details 로컬 입력은 재생을 바꾸지 않는다. 건너뛰기는 요청으로만 남고(`consumeSkipRequest` 로 꺼내 서버에 보낸다) 빨리감기는 받지 않는다(서버 재생 속도와 갈린다).
         *          재생이 끝나면(끝 프레임 · 건너뛰기 · 멈춤 · 다시 틀기) 표지가 풀린다. 틀기가 앞 재생의 표지를 풀므로 표지는 튼 뒤에 세운다.
         */
        [[nodiscard]] bool playRemote( int32 frame );
        /** @brief 원격 재생에서 쌓인 건너뛰기 요청을 꺼냅니다(꺼내면 지운다). 재생이 끝나면 요청도 지운다. */
        [[nodiscard]] bool consumeSkipRequest();
        /** @brief 재생 속도의 크기를 바꿉니다(재생 중에도). 방향은 `play` 가 정한다. 0 이하 · 유한하지 않은 값은 오류를 남기고 거절한다(false). */
        [[nodiscard]] bool setPlayRate( float32 playRate );
        /** @brief 지금 거꾸로 진행하는지입니다(튼 방향과 왕복이 뒤집은 방향). */
        FUNCTION( Watch = "Sequence.Reversed", Tooltip = "1 while the target's sequence plays backwards (negative rate or a ping-pong turn)" )
        bool isReversed() const { return _player.isReversed(); }
        /** @brief 반복 방식을 바꿉니다(재생 중에도). */
        void setLoopMode( LoopMode loopMode );
        /** @brief 컷씬 움직임 정책을 바꿉니다. 다음 재생부터 따른다(재생 중의 막기 요청은 끝내기가 같은 값으로 푼다). */
        void setPlayerMovement( SequencePlayerMovement movement ) { _playerMovement = movement; }
        /** @brief 시작할 때 스스로 틀지 정합니다(기본 참, 트리거가 트는 디렉터는 끈다). 코드 · 테스트가 쓰고 씬 파일은 PROPERTY 로 든다. */
        void setAutoPlay( bool bAutoPlay ) { _bAutoPlay = bAutoPlay ? SW_TRUE : SW_FALSE; }
        bool isAutoPlay() const { return _bAutoPlay == SW_TRUE; }
        /** @brief 범위 제한(`Confined`)의 대상 · 중심 · 반지름을 정합니다. 코드 · 테스트가 쓴다 — 씬 파일은 PROPERTY 로 든다. */
        void setConfine( GameObjectHandle target, GameObjectHandle center, float32 radius )
        {
            _confineTarget = target;
            _confineCenter = center;
            _confineRadius = radius;
        }
        /** @brief 이 플레이어가 지금 플레이어 입력(아래 레이어)을 막고 있으면 true 입니다(감시 값 `Sequence.InputBlocked`). */
        FUNCTION( Watch = "Sequence.InputBlocked", Tooltip = "1 while the target's sequence player blocks player movement, look and game actions with the Cutscene input layer" )
        bool isBlockingPlayerInput() const { return _cutscene.isBlockingInput(); }
        /** @brief 지금 플레이어에 걸린 재생 속도입니다(빨리감기 배율 포함, 감시 값 `Sequence.PlayRate`). */
        FUNCTION( Watch = "Sequence.PlayRate", Tooltip = "Play rate applied to the target's sequence player now (fast forward included; negative plays backwards)" )
        float32 getEffectivePlayRate() const { return _player.getPlayRate(); }
        /** @brief 재생 범위를 정합니다(`SequencePlayer::setPlaybackRange` — 시퀀스 안 · 시작 < 끝이 아니면 오류 · false). 시퀀스를 다시 열면 전체로 돌아간다. */
        [[nodiscard]] bool setPlaybackRange( int32 startFrame, int32 endFrame ) { return _player.setPlaybackRange( startFrame, endFrame ); }
        /** @brief 시퀀스를 재생 중이면 true 입니다(시나리오의 `WaitSequence` 가 끝을 기다린다). */
        bool isPlaying() const { return _player.isPlaying(); }
        /** @brief 지금 프레임입니다(디버거 · 감시 값). */
        FUNCTION( Watch = "Sequence.Frame", Tooltip = "Current frame of the target's sequence player" )
        int32 getCurrentFrame() const { return _player.getCurrentFrame(); }
        /** @brief 재생하는 시퀀스입니다. */
        const SequenceAsset& getAsset() const { return _player.getAsset(); }

        /** @brief 재생할 시퀀스를 바꿉니다(코드로 만든 시퀀스). 재생 중이었으면 먼저 끝낸다. 재생 위치는 그 시퀀스의 처음입니다. */
        void setSequence( const SequenceAsset& asset );
        /**
         * @brief @p source 의 시퀀스 · 속도 · 반복을 옮겨 시간만 재는 플레이어로 둡니다(스스로 틀기는 끈다). 재생 중이었으면 먼저 끝냅니다.
         * @details 시간만 재는 재생은 바인딩을 갖지 않고 오브젝트 · 화면 · 입력 · 이벤트에 아무것도 적용하지 않는다 — 끝과 건너뛰기만 판정한다. 같은 시퀀스의 재생 둘이 같은 오브젝트를
         *          겹쳐 움직일 수 없다(적용하는 재생은 씬의 디렉터 하나 — 언리얼 `Client` RPC 컷씬은 서버가 틀지 않고, 유니티 Timeline 은 바인딩 하나를 디렉터 하나가 쥔다).
         *          서버가 다른 플레이어만 보는 재생을 따로 재는 자리(`SequenceTriggerComponent`)가 쓴다.
         */
        void copyTimelineFrom( const SequencePlayerComponent& source );
        /** @brief 재생할 시퀀스 파일을 바꾸고 바로 엽니다. 못 열면 경고하고 빈 시퀀스입니다. */
        void setSequencePath( string_view path );
        /** @brief 재생할 시퀀스 파일 경로입니다. */
        const string& getSequencePath() const { return _sequencePath.path(); }

        /** @brief 바인딩 @p bindingID 를 @p object 에 묶습니다(이미 칸이 있으면 바꾼다, 무효 핸들이면 칸을 지운다). `kSequenceNoBinding` 은 오류를 남기고 무시한다. 코드 · 테스트 · 에디터가 쓴다 — 씬 파일은 PROPERTY 로 든다. */
        void setBinding( uint32 bindingID, GameObjectHandle object );
        /** @brief 씬의 바인딩 표입니다. */
        const vector<SequenceBindingSlot>& getBindings() const { return _listBinding; }
        /** @brief 바인딩을 오브젝트로 푸는 창입니다(스폰한 오브젝트 포함). 에디터 미리보기도 이 표로 푼다. */
        SequenceBindingView makeBindingView() const;
        /** @brief 바인딩 @p bindingID 가 묶인 살아 있는 오브젝트입니다. 없으면 nullptr 입니다. */
        GameObject* findBoundObject( uint32 bindingID ) const;
        /** @brief 최근 재생 기록입니다(컷씬 디버거 · 감시 값 `Sequence.History`). */
        const SequencePlaybackHistory& getHistory() const { return _history; }

        /**
         * @brief 이벤트 항목을 지날 때 호출할 델리게이트를 등록합니다(언리얼 시퀀서 이벤트 트랙, 유니티 Timeline Signal 에 해당합니다).
         * @details 한 갱신에 지난 이벤트를 시간 순서로(루프를 되감았으면 되감기 전 끝 구간부터) 모두 알린다. 로그와 달리 Shipping 에서도 호출된다.
         *          돌려준 구독이 사라지면 뗍니다. 이 컴포넌트가 먼저 사라지면 구독은 무효가 됩니다.
         */
        [[nodiscard]] Subscription registerSequenceEvent( const OnSequenceEventDelegate& delegate );
        /**
         * @brief 카메라 신호를 받을 델리게이트를 등록합니다. 엔진은 카메라 디렉터를 모르므로 블렌드 · 프리셋 · 흔들림은 듣는 쪽(게임 프레임워크)이 합니다.
         * @details 한 갱신의 신호는 `SequenceTimelineUtil::collectPlaybackCameraSignals` 순서로 낸다. 재생을 끝낼 때 컷이 덮고 있었으면 시네마틱 끝을 낸다.
         *          대기 뷰 신호는 카메라 매니저를 거쳐 LOD 까지 간다(`CameraManagerComponent` 의 대기 뷰 설명). 돌려준 구독이 사라지면 뗍니다.
         */
        [[nodiscard]] Subscription registerCameraSignal( const OnSequenceCameraSignalDelegate& delegate );
        /** @brief 재생이 정상으로 끝날 때(끝 프레임 · `skipToEnd`) 부를 델리게이트를 등록합니다. 끝내기(되돌림 · 컷 풀기)를 마친 뒤 부른다. 돌려준 구독이 사라지면 뗍니다. */
        [[nodiscard]] Subscription registerFinished( const OnSequenceFinishedDelegate& delegate );
        /** @brief 설정한 재생 빠르기(초당 프레임)입니다. 시작이 플레이어에 넘기고, 플레이어가 거절하면(0 이하) 틀지 않는다. 재생 중의 값은 플레이어 것을 쓴다. */
        float32 getFramesPerSecond() const { return _framesPerSecond; }

        /**
         * @brief 재생 진행(`SequencePlayer::serializeState`)과 되돌릴 값을 쓰고 읽습니다(`SW_COMPONENT_STATE_CODEC`). 키 · 세이브가 컷씬 도중에 걸려도 복원이 같은 틱 위치에서 잇는다.
         * @details 쥔 것 가운데 스폰 · 구간 · 컷 카메라 · 컷씬 입력은 싣지 않고 복원이 진행에서 다시 세운다(`resumePlayback`). 스폰은 파생이라 스냅샷에도 없다.
         *          읽기는 지금 재생을 되돌림 없이 놓고 시작한다(복원한 오브젝트 값 위에 시작 전 값을 쓰지 않는다). 읽지 못하면 멈춘 채 둔다.
         */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );
        /** @brief 시작 전에 받은 상태는 `_restore` 가 들고 있다가 `onBeginPlay` 가 스스로 틀기 대신 연다. */
        SW_DEFERRED_STATE_RESTORE( _restore );
        /** @brief 읽은 진행에서 재생을 다시 세웁니다(`resumePlayback`). */
        void onStateApplied( bool bRestored ) override;

    private:
        /**
         * @brief 재생 동안 거는 컷씬 조작(HUD 숨김 · 컷씬 입력 레이어 · 아래 레이어 막기 · 빨리감기 배율)입니다. 재생 시작이 걸고 끝내기가 푼다.
         * @details 무엇을 걸지와 읽은 입력으로 무엇을 할지(건너뛰기 · 속도)는 컴포넌트가 정한다.
         */
        class CutsceneControl
        {
        public:
            /** @brief 재생이 걸 조작입니다. */
            struct Params
            {
                bool _bHideHUD;    ///< 게임 HUD 레이어를 숨긴다
                bool _bReadInput;  ///< 컷씬 레이어를 켠다(건너뛰기 · 빨리감기 · 막기 가운데 하나라도 쓴다)
                bool _bBlockInput; ///< 아래 레이어(이동 · 시선 · 게임 동작)를 막는다
            };
            /** @brief 이번 틱의 컷씬 입력입니다. */
            struct Input
            {
                bool _bSkip{ false };        ///< 건너뛰기를 눌렀다
                bool _bFastForward{ false }; ///< 빨리감기를 누르고 있다
            };

            CutsceneControl();

            /** @brief @p params 의 조작을 겁니다. 입력이나 UI 가 없는 구성(전용 서버 · 하네스)이면 그 조작만 건너뛴다. @p sequencePath 는 오류 로그에 쓴다. */
            void acquire( const Params& params, const string& sequencePath );
            /** @brief 건 것을 모두 풉니다(빨리감기 배율은 1 로 돌아간다). */
            void release();
            /** @brief 누구든 누른 컷씬 입력입니다. 컷씬 레이어를 켜지 않았거나 @p owner 의 게임 시간이 멈췄으면 비었다(누르던 상태를 그대로 둔다). */
            [[nodiscard]] optional<Input> readInput( const GameObject& owner ) const;
            /** @brief 빨리감기를 누르거나 놓은 배율로 바꿉니다. 배율이 바뀌었으면 true 입니다. 설정(`EngineConfig`)이 없으면 오류를 남기고 배율을 두며 false 입니다. */
            [[nodiscard]] bool updateFastForward( bool bHeld, const string& sequencePath );

            /** @brief 재생 속도에 곱할 배율입니다(빨리감기가 아니면 1). */
            float32 getRateScale() const { return _rateScale; }
            bool    isBlockingInput() const { return _cutsceneBlock.isActive(); }
            /** @brief 풀 것(HUD 숨김 · 컷씬 레이어)이 있는지입니다. */
            bool isHolding() const { return _hudHide.isActive() || _cutsceneLayer.isActive(); }

        private:
            Subscription _hudHide;       ///< HUD 숨김 요청(`IUILayerVisibility`)
            Subscription _cutsceneLayer; ///< 켠 컷씬 레이어(`InputUsers::enableSharedLayer`)
            Subscription _cutsceneBlock; ///< 막기라 스택에 올린 컷씬 레이어
            float32      _rateScale;
        };

        /** @brief 읽은 진행이 재생 중이면 시작과 같은 길(바인딩 검사 · 컷씬 옵션)로 다시 세우고 지금 프레임을 이벤트 없이 적용합니다. */
        void resumePlayback();
        /** @brief `play` · `playFromFrame` 의 공통 시작입니다. @p startFrame 이 없으면 진행 방향의 처음에서 튼다. */
        void startPlayback( optional<int32> startFrame, PlayDirection direction );
        void applyTimeline( const SequencePlaybackStep& step );
        /** @brief 틱이 민 구간(`_pendingStep`)이 있으면 적용하고, 그 갱신에서 끝에 닿았으면 끝냅니다(게임 스레드, 틱 밖). */
        void applyPendingStep();
        /** @brief 끝에 닿아 멈춘 재생을 정상 끝으로 끝냅니다. 알림을 들은 쪽이 이미 끝냈거나 다시 틀었으면 아무것도 하지 않는다. */
        void finishIfAtEnd();
        /** @brief 재생을 끝냅니다(클래스 머리말의 재생 계약). @p type 는 기록에 남길 끝의 종류입니다. 쥔 것이 없으면 아무것도 하지 않는다. */
        void endPlayback( SequenceHistoryType type );
        /** @brief 카메라 신호의 초 단위 값과 대상을 채워 알리고 기록합니다. */
        void broadcastCameraSignals( vector<SequenceCameraSignal>& inoutListSignal );
        /** @brief `_sequencePath` 의 시퀀스를 플레이어에 엽니다. 경로가 비었으면 아무것도 하지 않고, 열지 못하면 경고합니다. */
        void loadSequenceFromPath();
        /** @brief 재생에 필요한 바인딩이 모두 묶였으면 true 입니다. 아니면 비어 있는 바인딩마다 오류와 기록을 남긴다. */
        [[nodiscard]] bool validateBindings();
        /** @brief 범위 제한(`Confined`)에 필요한 칸(대상 · 중심 · 반지름)이 찼으면 true 입니다. 아니면 오류를 남긴다(제한 없이 트는 길은 없다). */
        [[nodiscard]] bool validateConfine() const;
        /** @brief 컷씬 칸(HUD 숨김 · 움직임 정책 · 건너뛰기 · 빨리감기)대로 조작을 겁니다. 시작과 복원이 부른다. */
        void acquireCutscene();
        /** @brief 건너뛰기 · 빨리감기 입력을 따릅니다(틱. 게임이 멈춰 있으면 읽지 않는다). 로컬 재생에서 건너뛰기를 눌렀으면 true 이고, 원격 재생은 요청만 남긴다. */
        [[nodiscard]] bool readCutsceneInput();
        /** @brief 범위 제한 대상을 중심 둘레 반지름 안으로 되돌립니다(틱 뒤). */
        void applyConfine();
        /** @brief 이 씬 · 지금 시퀀스 · 바인딩 표 · 플레이어의 속도로 만든 재생 문맥입니다. */
        SequencePlayback::Context makePlaybackContext() const;

    private:
        PROPERTY( Category = "Sequence", DisplayName = "Sequence", Tooltip = "Sequence asset (.seq.xml)" )
        AssetRef<SequenceAsset> _sequencePath;
        /** @brief 시퀀스의 바인딩 id 마다 이 씬의 오브젝트입니다. 같은 시퀀스를 다른 씬에서 다른 오브젝트에 묶어 다시 쓴다. */
        PROPERTY( Category = "Sequence", DisplayName = "Bindings", Tooltip = "Scene object for each binding id of the sequence" )
        vector<SequenceBindingSlot> _listBinding{};
        PROPERTY( Category = "Playback", DisplayName = "Frames Per Second", Min = 1.0, Max = 120.0 )
        float32 _framesPerSecond{ 30.0f };
        /** @brief 재생 속도의 크기입니다. 방향은 `play` 의 `PlayDirection` 이다. 0 이하면 시작에서 오류로 틀지 않는다. */
        PROPERTY( Category = "Playback", DisplayName = "Play Rate", Tooltip = "Playback speed above 0; the direction comes from Play (0 or below is rejected)" )
        float32 _playRate{ 1.0f };

        /** @brief 이번 틱이 민 재생 구간입니다 — 틱 뒤 작업이 묶인 오브젝트에 적용한다(틱 뒤 작업은 값을 캡처하지 않는다). 끝낸 재생의 구간을 적용하지 않도록 끝내기가 비운다. 저장하지 않는다. */
        PROPERTY( NoSave )
        optional<SequencePlaybackStep> _pendingStep;
        PROPERTY( Category = "Cutscene", DisplayName = "Player Movement", Tooltip = "Player input during playback: free, blocked (movement, look and game actions), or confined to a radius" )
        SequencePlayerMovement _playerMovement{ SequencePlayerMovement::Free };
        /** @brief 범위 제한을 받는 오브젝트(보통 플레이어 폰)입니다. `Confined` 일 때 필수입니다. */
        PROPERTY( Category = "Cutscene", DisplayName = "Confine Target", Tooltip = "Confined: object kept inside the radius (usually the player pawn)" )
        GameObjectHandle _confineTarget{};
        /** @brief 범위 제한의 중심 오브젝트입니다. `Confined` 일 때 필수입니다. */
        PROPERTY( Category = "Cutscene", DisplayName = "Confine Center", Tooltip = "Confined: object at the center of the allowed circle" )
        GameObjectHandle _confineCenter{};
        PROPERTY( Category = "Cutscene", DisplayName = "Confine Radius", Min = 0.0, Units = m, Tooltip = "Confined: radius of the allowed circle on the ground plane" )
        float32 _confineRadius{ 0.0f };
        PROPERTY( Category = "Playback", DisplayName = "Loop Mode", Tooltip = "At the end of the range: stop, loop, or ping-pong" )
        LoopMode _loopMode{ LoopMode::Once };
        PROPERTY( Category = "Playback", DisplayName = "Auto Play" )
        uint8 _bAutoPlay : 1;
        PROPERTY( Category = "Cutscene", DisplayName = "Hide HUD", Tooltip = "Hide the game HUD layer during playback" )
        uint8 _bHideHUD : 1;
        PROPERTY( Category = "Cutscene", DisplayName = "Skippable", Tooltip = "The cutscene input map's Cutscene.Skip jumps to the end" )
        uint8 _bSkippable : 1;
        PROPERTY( Category = "Cutscene", DisplayName = "Fast Forward", Tooltip = "Holding Cutscene.FastForward multiplies the play rate (EngineConfig _sequencer._fastForwardRate)" )
        uint8 _bAllowFastForward : 1;
        PROPERTY( NoSave )
        uint8 _bTimelineOnly : 1; ///< 시간만 잰다(`copyTimelineFrom`). 저장하지 않는다
        PROPERTY( NoSave )
        uint8 _bRemoteDriven : 1; ///< 서버가 쥔 재생이다(`playRemote`). 저장하지 않는다. 런타임만 읽어 getter 가 없고 테스트는 반사 칸으로 읽는다
        PROPERTY( NoSave )
        uint8 _bSkipRequested : 1; ///< 원격 재생에서 건너뛰기를 눌렀다(`consumeSkipRequest`). 저장하지 않는다
        PROPERTY( NoSave )
        uint8 _bPlaybackActive : 1; ///< 튼 재생을 아직 끝내지 않았다. 끝에 닿은 플레이어는 멈춰 있어도(`isPlaying` 거짓) 끝내기 전까지 참이다. 저장하지 않는다
        PROPERTY( NoSave )
        CutsceneControl _cutscene; ///< 재생 동안 건 컷씬 조작. 저장하지 않고 복원이 다시 건다
        PROPERTY( NoSave )
        SequencePlayer _player; ///< 진행은 상태 코덱(`serializeState`)이 싣는다
        PROPERTY( NoSave )
        SequencePlayback _playback; ///< 재생이 씬에 건 것. 되돌릴 값만 상태 코덱(`serializeState`)이 싣고 나머지는 복원이 다시 세운다
        /** @brief 최근 재생 기록입니다. 저장하지 않는다. */
        PROPERTY( NoSave )
        SequencePlaybackHistory _history;
        PROPERTY( CustomSave )
        DeferredStateRestore _restore; ///< 시작 전에 받은 상태
        /** @brief 이벤트 항목 구독자들입니다. 저장하지 않습니다. 코드가 등록하는 것이기 때문입니다. */
        MulticastDelegate<void( const FiredEvent& )> _sequenceEventMulticast;
        /** @brief 카메라 신호 구독자들입니다. 저장하지 않습니다. */
        MulticastDelegate<void( const SequenceCameraSignal& )> _cameraSignalMulticast;
        /** @brief 정상 끝 구독자들입니다. 저장하지 않습니다. */
        MulticastDelegate<void()> _finishedMulticast;
    };
} // namespace sw
