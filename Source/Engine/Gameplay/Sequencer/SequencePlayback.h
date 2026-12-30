/**
 * @file SequencePlayback.h
 * @brief 시퀀스 한 번의 재생이 씬에 거는 것(스폰 · 구간 동작 · 카메라 컷 · 되돌릴 값)과 그 규칙입니다. 플레이어(`SequencePlayerComponent`)와 에디터 미리보기가 하나씩 든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Gameplay/Sequencer/SequenceTimelineUtil.h"

namespace sw
{
    struct SequencePlaybackStep;

    class AnimationClip;
    class Component;
    class GameObject;
    class GameObjectManager;
    class SequencePlayer;
    class StateIO;

    /** @brief 구간 처리기가 있는 항목(애니메이션 · 소리 · 자막) 하나의 재생 상태입니다. 들어간 뒤 나갈 때까지 산다. */
    struct SW_API SequenceSpanState
    {
        SharedAssetRef<AnimationClip> _clip;             ///< 애니메이션: 들어갈 때 잡은 클립(머무는 동안 다시 찾지 않는다)
        Subscription                  _animatorOverride; ///< 애니메이션: 대상 애니메이터에 연 덮어쓰기 자리(놓으면 이 구간의 것만 사라진다)
        uint64                        _overrideID;       ///< 애니메이션: 그 자리의 번호
        SoundPlayingID                _playingID;        ///< 소리: 낸 소리의 재생 id(엔진이 없으면 0)
        uint32                        _subtitleLineID;   ///< 자막: 올린 줄 번호(`ISubtitleSink::postSubtitle`, 없으면 0) — 나갈 때(멈춤 · 되감기 · 건너뛰기) 내린다
        uint32                        _itemIndex;        ///< 시퀀스의 항목 번호
        uint8                         _bInside  : 1;
        [[maybe_unused]] uint8        _reserved : 7;

        explicit SequenceSpanState( uint32 itemIndex );
        ~SequenceSpanState() = default;

        // 덮어쓰기 자리의 주인이라 복사하지 않는다.
        SequenceSpanState( const SequenceSpanState& )                = delete;
        SequenceSpanState& operator=( const SequenceSpanState& )     = delete;
        SequenceSpanState( SequenceSpanState&& ) noexcept            = default;
        SequenceSpanState& operator=( SequenceSpanState&& ) noexcept = default;
    };

    /** @brief 구간 종류의 동작 — 들어갈 때, 머무는 프레임마다, 나갈 때(멈춤 · 되감기 포함)입니다. 없는 단계는 nullptr 입니다. 종류 표의 줄이 가리킨다(`SequenceItemTypeInfo::_pSpanHandler`). */
    struct SequenceSpanHandler
    {
        /**
         * @brief 구간 처리기에 넘기는 한 번의 문맥입니다. 대상은 바인딩이 묶인 오브젝트이고 바인딩이 없는 항목이면 nullptr 입니다.
         */
        struct Context
        {
            GameObjectManager*       _pManager{ nullptr };
            const SequenceAsset*     _pAsset{ nullptr }; ///< 항목의 시퀀스 — 바인딩의 표시 이름(자막 화자)을 여기서 읽는다
            const SequenceTrackItem* _pItem{ nullptr };
            GameObject*              _pTarget{ nullptr };
            SequenceSpanState*       _pState{ nullptr };
            float32                  _framesPerSecond;
            float32                  _playRate; ///< 재생 속도(부호는 방향). 벽시계 길이(자막이 보이는 시간)는 시퀀스 길이 ÷ |속도| 다(`SequenceTimelineUtil::toWallSeconds`)
            int32                    _frame{ 0 };

            /** @brief fps 와 속도는 기본값 없이 받는다. 플레이어(`SequencePlayer::setFramesPerSecond` · `setPlayRate`)가 0 이하를 거절하므로 여기 오는 값은 fps > 0, 속도 ≠ 0 이다(단언). */
            Context( float32 framesPerSecond, float32 playRate );
        };

        void ( *_pEnter )( const Context& context );
        void ( *_pUpdate )( const Context& context );
        void ( *_pExit )( const Context& context );
    };

    /**
     * @class SequencePlayback
     * @brief 시퀀스 한 번의 재생이 씬에 거는 것을 쥐고, 갱신마다 적용(`apply`)하고 끝낼 때 거둡니다(`release`).
     * @details 시간을 미는 일은 `SequencePlayer` 가, 재생을 틀고 끝내는 결정과 알림은 주인이 한다. 매니저 · 에셋 · 바인딩은 재생보다 먼저 사라질 수 있어 쥐지 않고 부를 때마다 문맥으로 받는다.
     */
    class SW_API SequencePlayback
    {
    public:
        /** @brief 한 호출이 보는 씬과 시퀀스입니다. 가리키는 것은 부르는 쪽이 쥐고, 호출 동안만 쓴다. */
        struct Context
        {
            GameObjectManager*                 _pManager; ///< 없으면(에디터에 씬이 없다) 대상을 찾지 않는다
            const SequenceAsset&               _asset;
            const vector<SequenceBindingSlot>& _listSlot;
            float32                            _framesPerSecond;
            float32                            _playRate; ///< 재생 속도(부호는 방향)
        };

        /** @brief 갱신 하나가 지나거나 들어간 항목들입니다. 가리키는 항목은 에셋의 원소라 에셋보다 오래 살지 않습니다. */
        struct AppliedItems
        {
            vector<const SequenceTrackItem*> _listCrossedEvent; ///< 문턱을 넘은 이벤트(구간 순서대로)
            vector<const SequenceTrackItem*> _listEnteredSpan;  ///< 이번에 들어간 구간(재생 기록 `SequenceHistoryType::Span`)
        };

        SequencePlayback();
        ~SequencePlayback() = default;

        // 스폰한 오브젝트 · 컷 자리의 주인이다.
        SequencePlayback( const SequencePlayback& )            = delete;
        SequencePlayback& operator=( const SequencePlayback& ) = delete;
        SequencePlayback( SequencePlayback&& )                 = delete;
        SequencePlayback& operator=( SequencePlayback&& )      = delete;

        /** @brief 재생 전 상태(클립 대상의 활성 · 키 트랙 대상의 값)를 기억합니다(`SequenceFinishPolicy::RestoreState`). `release` 가 되돌린다. 묶이지 않은 대상은 건너뛴다. */
        void captureRestore( const Context& context );
        /** @brief 기억한 재생 전 상태를 되돌리지 않고 버립니다(복원한 오브젝트 값 위에 시작 전 값을 쓰지 않는다). */
        void discardRestore();
        /**
         * @brief 갱신 하나를 적용합니다 — 지금 프레임의 상태(클립 활성 · 컷 · 키 트랙), 지난 이벤트, 스폰, 구간 동작 차례입니다.
         * @param pSpawner 스폰 항목의 부모 컴포넌트입니다. 스폰은 이 컴포넌트의 파생(`Component::spawnChild`, 열쇠 = 항목 번호)이라 스냅샷에 실리지 않는다. nullptr 이면 스폰하지 않는다(미리보기).
         * @details 묶이지 않은 바인딩의 항목 · 트랙은 건너뛴다(재생은 시작 때 누락을 오류로 멈춘다 — `SequencePlayerComponent::play`).
         *          이벤트는 지난 구간(`PlaybackSegment::hasCrossed`)이 있어야 난다. 역방향도 쏘고(언리얼 이벤트 트랙의 기본), 점프 · 미리보기(`SequencePlaybackStep::makeEmpty`)는 구간이 없어 쏘지 않는다.
         */
        [[nodiscard]] AppliedItems apply( const Context& context, const SequencePlaybackStep& step, const Component* pSpawner );
        /** @brief 쥔 것을 모두 거둡니다 — 구간을 나가고, 스폰을 지우고, 컷을 풀고, 기억했으면 재생 전 상태로 되돌린다. */
        void release( const Context& context );

        /** @brief 거둘 것(스폰 · 구간 · 컷 · 되돌릴 값)이 하나라도 있는지입니다. */
        [[nodiscard]] bool isHolding() const;
        /** @brief 바인딩을 오브젝트로 푸는 창입니다(이 재생이 스폰한 오브젝트 포함). */
        [[nodiscard]] SequenceBindingView makeBindingView( const Context& context ) const;

        /**
         * @brief 되돌릴 값과 재생 진행(@p inoutPlayer)을 쓰고 읽습니다. 스폰 · 구간 · 컷은 싣지 않는다(복원이 진행에서 다시 세운다).
         * @details 진행이 마지막 칸이라 읽기는 진행까지 맞을 때만 되돌릴 값을 옮긴다. 그 앞에서 지면 아무것도 바뀌지 않는다.
         */
        void serializeState( StateIO& io, SequencePlayer& inoutPlayer );

    private:
        /** @brief 재생 전 대상의 값 하나입니다. 출처는 항목(클립의 활성 상태) 또는 키 트랙(채널 값)이고, 대상은 되돌릴 때 바인딩으로 다시 찾는다. */
        struct RestoreEntry
        {
            float64                _arrValue[kSequenceMaxChannelCount]; ///< 키 트랙: 채널 순서의 값(`SequenceTimelineUtil::readTrackValues`). 프로퍼티 트랙의 int64 · float64 값을 반올림 없이 되돌리려고 float64 다
            uint32                 _sourceIndex;                        ///< 항목 또는 키 트랙 번호
            uint8                  _bFromTrack : 1;                     ///< 참이면 키 트랙, 거짓이면 항목
            uint8                  _bActive    : 1;                     ///< 항목: 재생 전 활성 상태
            uint8                  _bUnset     : 1;                     ///< 키 트랙: 재생 전에 덮어쓰지 않던 값(머티리얼 · 이펙트 파라미터)
            [[maybe_unused]] uint8 _reserved   : 5;

            RestoreEntry();
        };

        /** @brief 그 프레임의 클립 활성 상태, 카메라 컷, 키 트랙 값을 적용합니다. */
        void applyFrame( const Context& context, int32 frame );
        /**
         * @brief 스폰 항목을 @p frame 에 맞춥니다 — 구간 시작 `getPrerollFrames` 프레임 앞부터 프리팹을 꺼 둔 채 스폰하고, 구간 동안 켜고, 구간(끝)이 지나거나 되감아 창을 벗어나면 지웁니다. 오브젝트 이름은 바인딩 이름이다.
         * @details 프리롤 동안 꺼 둔 채 두는 까닭: 프리팹의 메시 · 머티리얼 · 애니메이션 에셋이 읽히고 PSO 가 만들어져(`FrameRenderer` 가 씬의 머티리얼마다 만든다) 컷의 첫 프레임이
         *          튀지 않는다. 스폰은 컴포넌트 틱 중이면 상태가 틱 뒤에 채워지므로(`PrefabCache::spawn`) 끄기도 틱 뒤로 미룬다. 프리팹 캐시가 없는 매니저는 오류를 남기고 아무것도 하지 않는다.
         */
        void applySpawns( const Context& context, int32 frame, const Component& spawner );
        /**
         * @brief 구간 처리기가 있는 항목을 @p frame 에 맞춥니다 — 구간에 들어가면 들어가기, 머무는 동안 머물기, 벗어나면 나가기를 부르고, 이번에 들어간 항목을 @p outListEntered 에 더한다.
         * @details 구간은 상태다 — 지금 프레임이 안이면 들어가 있고 밖이면 나가 있다(방향 · 점프와 상관없이 바뀔 때 한 번). 한 갱신에 통째로 지나친 구간은 들어가지 않는다(언리얼 섹션 평가).
         *          대상이 필요한 항목인데 바인딩이 묶이지 않았으면 들어가지 않는다.
         */
        void applySpans( const Context& context, int32 frame, vector<const SequenceTrackItem*>& outListEntered );
        /** @brief 들어가 있는 구간을 모두 나갑니다(소리를 멈추고 애니메이션 덮어쓰기를 끈다). */
        void releaseSpans( const Context& context );
        /** @brief 기억한 상태로 대상을 되돌립니다. */
        void applyRestore( const Context& context ) const;

    private:
        vector<SequenceSpawnedObject> _listSpawned; ///< 스폰한 오브젝트 — 그 항목의 바인딩이 된다(`SequenceBindingView`)
        vector<SequenceSpanState>     _listSpan;
        vector<RestoreEntry>          _listRestore;
        Subscription                  _cameraCut;            ///< 카메라 컷 자리(`CameraRegistry::setCutCamera`). 컷 트랙이 있는 시퀀스만 쥔다
        uint8                         _bRestoreCaptured : 1; ///< `_listRestore` 가 이번 재생의 시작 상태다
        [[maybe_unused]] uint8        _reserved         : 7;
    };
} // namespace sw
