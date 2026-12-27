/**
 * @file SequenceTimelineUtil.h
 * @brief SequenceAsset 프레임을 씬 오브젝트(활성 상태, 키 트랙 값, 게임 카메라, 구간 동작)에 적용합니다. 대상은 바인딩 id 로 찾습니다(`SequenceBindingView`).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/PlaybackSegment.h"

#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Gameplay/Sequencer/SequenceAsset.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct PropertyInfo;
    struct SequenceKeyTrack;
    struct SequencePlaybackStep;

    class AnimationClip;
    class Component;
    struct AnimatedValue;
    class GameObject;
    class GameObjectManager;
    class SequenceAsset;
    class SequencePlayer;

    /** @brief 시퀀스가 카메라 쪽에 내는 신호의 종류입니다. 듣는 쪽(게임 프레임워크의 카메라)이 블렌드 · 흔들림 · 대기 뷰로 바꿉니다. */
    ENUM()
    enum class SequenceCameraSignalType : uint8
    {
        CutBegin       ENUMERATOR( DisplayName = "cut" ) = 0,      ///< 덮는 카메라 컷이 바뀌었다 — 대상 카메라의 디렉터가 `_preset` 을 켠다
        CinematicBegin ENUMERATOR( DisplayName = "blend in" ),     ///< 컷이 없던 때 첫 컷이 시작했다 — 게임 카메라 화면에서 `_blend` 동안 섞어 들어간다
        CinematicEnd   ENUMERATOR( DisplayName = "blend out" ),    ///< 덮던 컷이 모두 끝났다(재생을 멈춘 때 포함) — 마지막 컷 화면에서 게임 카메라로 `_blend` 동안 섞어 나온다
        CutPrewarm     ENUMERATOR( DisplayName = "standby view" ), ///< 컷이 `_framesUntil` 프레임 뒤에 시작한다 — 그 카메라를 "곧 볼 시점(대기 뷰)" 으로 등록할 때(언리얼 preroll)
        PlaybackEnd    ENUMERATOR( DisplayName = "playback end" ), ///< 재생이 끝났다(끝 · 멈춤 — 컷이 덮고 있었으면 `CinematicEnd` 다음). 항목 · 대상이 없다
        Shake          ENUMERATOR( DisplayName = "shake" ),        ///< 카메라 흔들림 항목이 시작했다 — 대상 카메라를 구간 길이만큼 흔든다
    };

    /**
     * @brief 시퀀스 카메라 신호 하나입니다. 항목은 신호를 낸 순간의 사본이라 에셋이 바뀌어도 유효합니다.
     * @details 프레임 단위 값만 타임라인이 채우고, 초 단위 값(`_secondsUntil`, `_duration`, 컷 바뀜의 `_blend`)과 대상(`_target`)은 재생 빠르기와 바인딩을 아는
     *          `SequencePlayerComponent` 가 채운다. 프레임에서 바꾼 초 칸은 모두 벽시계 초다(`SequenceTimelineUtil::toWallSeconds` — 2 배속이면 반).
     */
    struct SequenceCameraSignal
    {
        SequenceTrackItem        _item{};                               ///< 그 컷 · 흔들림 항목(끝 신호는 덮던 마지막 컷)
        GameObjectHandle         _target{};                             ///< 항목의 바인딩이 묶인 오브젝트(컷 카메라 · 흔들 카메라). 묶이지 않았으면 무효다
        int32                    _framesUntil{ 0 };                     ///< 대기 뷰: 컷 시작까지 남은 프레임
        float32                  _secondsUntil{ 0.0f };                 ///< 대기 뷰: 컷 시작까지 남은 벽시계 초
        Duration                 _duration{};                           ///< 흔들림: 구간 길이(벽시계 초)
        Duration                 _blend{};                              ///< 시네마틱 시작 · 끝 · 컷 바뀜: 섞는 시간(초). 0 이면 끊어 바꾼다(컷 바뀜은 `_blendFrames` 를 플레이어가 벽시계 초로 바꾼다)
        int32                    _blendFrames{ 0 };                     ///< 컷 바뀜: 앞 컷에서 섞는 프레임(그 컷의 Ease In, 역방향이면 Ease Out). 0 이면 끊는다
        BlendCurve               _blendCurve{ BlendCurve::SmoothStep }; ///< 컷 바뀜: 섞는 곡선(그 컷의 이징 곡선)
        SequenceCameraSignalType _type{ SequenceCameraSignalType::CutBegin };
    };

    /** @brief 지난 이벤트 항목 하나입니다(`SequencePlayerComponent::registerSequenceEvent`). 항목은 알림 동안만 유효한 사본이고, 대상은 바인딩이 묶인 오브젝트입니다(없으면 무효). */
    struct SequenceFiredEvent
    {
        SequenceTrackItem _item{};
        GameObjectHandle  _target{};
    };

    /**
     * @struct SequenceBindingSlot
     * @brief 씬의 바인딩 하나 — 시퀀스의 바인딩 id 에 묶인 오브젝트입니다(유니티 PlayableDirector 의 바인딩 표 한 줄).
     * @details 오브젝트는 핸들 PROPERTY 라 씬 파일에는 씬 오브젝트의 파일 id 로 적히고 로드 때 이 실행의 오브젝트로 바뀐다(`ObjectStateBatch`) — 이름을 바꿔도 끊기지 않는다.
     */
    REFLECT()
    struct SW_API SequenceBindingSlot
    {
        REFLECT_BODY();

        PROPERTY( Min = 1, Tooltip = "Binding id in the sequence" )
        uint32 _binding{ kSequenceNoBinding };
        PROPERTY( Tooltip = "Scene object the binding drives" )
        GameObjectHandle _object{};
    };

    /** @brief 시퀀스가 스폰한 오브젝트 하나입니다. 항목 번호로 어느 스폰 항목의 것인지 안다. 스폰에 실패했으면 `_object` 가 무효이고 그 구간이 끝날 때까지 다시 시도하지 않는다. */
    struct SequenceSpawnedObject
    {
        uint32           _itemIndex{ 0 };
        GameObjectHandle _object{};
    };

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

    /**
     * @brief 재생 전 대상의 값 하나입니다(`SequenceFinishPolicy::RestoreState`). 출처는 항목(클립의 활성 상태) 또는 키 트랙(채널 값)이고, 대상은 되돌릴 때 바인딩으로 다시 찾는다.
     */
    struct SW_API SequenceRestoreEntry
    {
        float64                _arrValue[kSequenceMaxChannelCount]; ///< 키 트랙: 채널 순서의 값(`SequenceTimelineUtil::readTrackValues`). 프로퍼티 트랙의 int64 · float64 값을 반올림 없이 되돌리려고 float64 다
        uint32                 _sourceIndex;                        ///< 항목 또는 키 트랙 번호
        uint8                  _bFromTrack : 1;                     ///< 참이면 키 트랙, 거짓이면 항목
        uint8                  _bActive    : 1;                     ///< 항목: 재생 전 활성 상태
        uint8                  _bUnset     : 1;                     ///< 키 트랙: 재생 전에 덮어쓰지 않던 값(머티리얼 · 이펙트 파라미터)
        [[maybe_unused]] uint8 _reserved   : 5;

        SequenceRestoreEntry();
    };

    /** @brief 시퀀스가 재생 · 미리보기 동안 쥐는 것들입니다(스폰한 오브젝트, 구간 상태, 되돌릴 값). 플레이어와 에디터 미리보기가 하나씩 든다. 플레이어는 되돌릴 값만 상태에 싣는다(`SequencePlayerComponent::serializeState`). */
    struct SW_API SequencePlaybackState
    {
        vector<SequenceSpawnedObject> _listSpawned;
        vector<SequenceSpanState>     _listSpan;
        vector<SequenceRestoreEntry>  _listRestore;
        Subscription                  _cameraCut;            ///< 카메라 컷 자리(`CameraRegistry::setCutCamera`). 컷 트랙이 있는 시퀀스만 쥔다
        uint8                         _bRestoreCaptured : 1; ///< `_listRestore` 가 이번 재생의 시작 상태다
        [[maybe_unused]] uint8        _reserved         : 7;

        SequencePlaybackState();
        ~SequencePlaybackState() = default;

        SequencePlaybackState( const SequencePlaybackState& )            = delete;
        SequencePlaybackState& operator=( const SequencePlaybackState& ) = delete;
        SequencePlaybackState( SequencePlaybackState&& )                 = delete;
        SequencePlaybackState& operator=( SequencePlaybackState&& )      = delete;
    };

    /**
     * @brief 바인딩 id 를 오브젝트로 푸는 창입니다. 스폰 바인딩은 시퀀스가 스폰한 오브젝트, 나머지는 씬의 바인딩 표(`SequenceBindingSlot`)입니다. 이름으로 찾는 길은 없다.
     * @details 가리키는 것은 부르는 쪽(플레이어 · 에디터 미리보기)이 쥔다. 창은 한 호출 동안만 쓴다.
     */
    struct SW_API SequenceBindingView
    {
        const SequenceAsset*                 _pAsset{ nullptr };
        const vector<SequenceBindingSlot>*   _pListSlot{ nullptr };
        const vector<SequenceSpawnedObject>* _pListSpawned{ nullptr };

        /** @brief 바인딩 @p bindingID 의 오브젝트 핸들입니다. 스폰 바인딩이면 스폰한 오브젝트(아직 없으면 무효), 아니면 표의 칸이고 칸이 없으면 무효입니다. */
        [[nodiscard]] GameObjectHandle findHandle( uint32 bindingID ) const;
        /**
         * @brief 모든 바인딩을 `findHandle` 과 같은 우선순위로 한 번에 풉니다(@p outMapHandle 을 비우고 채운다). 없는 id 는 `findHandle` 이 무효를 주는 것과 같습니다.
         * @details 바인딩마다 `findHandle` 을 부르면 그때마다 항목 표를 훑는다(1024 × 4096) — 모든 바인딩을 프레임마다 보는 창이 씁니다.
         */
        void collectHandles( unordered_map<uint32, GameObjectHandle>& outMapHandle ) const;
        /** @brief 표에 바인딩 @p bindingID 의 칸이 있는지입니다(스폰 바인딩은 표에 두지 않는다). */
        [[nodiscard]] bool hasSlot( uint32 bindingID ) const;
    };

    /**
     * @brief 구간 처리기에 넘기는 한 번의 문맥입니다. 대상은 바인딩이 묶인 오브젝트이고 바인딩이 없는 항목이면 nullptr 입니다.
     */
    struct SequenceSpanContext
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
        SequenceSpanContext( float32 framesPerSecond, float32 playRate );
    };

    /** @brief 구간 종류의 동작 — 들어갈 때, 머무는 프레임마다, 나갈 때(멈춤 · 되감기 포함)입니다. 없는 단계는 nullptr 입니다. 종류 표의 줄이 가리킨다(`SequenceItemTypeInfo::_pSpanHandler`). */
    struct SequenceSpanHandler
    {
        void ( *_pEnter )( const SequenceSpanContext& context );
        void ( *_pUpdate )( const SequenceSpanContext& context );
        void ( *_pExit )( const SequenceSpanContext& context );
    };

    /**
     * @brief 키 트랙 종류의 값 코드 — 프레임의 키 값을 대상에 쓰기, 대상의 지금 값을 채널 순서로 읽기, 읽은 값을 그대로 되돌려 쓰기입니다. 종류 표의 줄이 가리킨다(`SequenceTrackTypeInfo::_pHandler`).
     * @details 대상(@p pTarget)은 nullptr 이 아니다 — 부르는 쪽(`applyFrame` · `readTrackValues` · `writeTrackValues`)이 먼저 본다. 읽기는 대상에 그 값이 없으면 false 다.
     */
    struct SequenceTrackHandler
    {
        void ( *_pApply )( GameObject* pTarget, const SequenceKeyTrack& track, float32 frame );
        bool ( *_pRead )( GameObject* pTarget, const SequenceKeyTrack& track, float64* pOutArrValue );
        void ( *_pWrite )( GameObject* pTarget, const SequenceKeyTrack& track, const float64* pArrValue );
    };

    /**
     * @brief 시퀀서 타임라인을 GameObject 에 반영하는 공용 도우미입니다.
     */
    struct SW_API SequenceTimelineUtil
    {
        /**
         * @brief 그 프레임의 클립 활성 상태, 카메라 컷, 키 트랙 값을 적용합니다(상태 — 이벤트는 보지 않는다, `applyPlayback`).
         * @details 묶이지 않은 바인딩의 항목 · 트랙은 건너뛴다(재생은 시작 때 누락을 오류로 멈춘다 — `SequencePlayerComponent::play`). 구간 동작은 `applySpans` 가 따로 돈다.
         * @param inoutCameraCut 컷 트랙이 있는 시퀀스가 재생 동안 쥐는 컷 자리(`CameraRegistry::setCutCamera`). 끝낼 때 부르는 쪽이 푼다.
         */
        static void applyFrame( GameObjectManager* pManager, const SequenceAsset& asset, const SequenceBindingView& bindings, int32 frame, Subscription& inoutCameraCut );
        /**
         * @brief 플레이어의 갱신 하나를 적용합니다 — 지금 프레임의 상태(`applyFrame`)를 쓰고, 지난 구간마다(`PlaybackSegment::hasCrossed`) 문턱을 넘은 이벤트를 구간 순서대로 모읍니다.
         * @param pOutListCrossedEvent nullptr 가 아니면 이번에 지난 이벤트 항목들로 채웁니다(먼저 비웁니다). 가리키는 항목은 @p asset 의 원소라 에셋보다 오래 살지 않습니다.
         * @details 역방향 구간도 쏜다(언리얼 이벤트 트랙의 기본). 점프 갱신(구간 없음)은 쏘지 않는다.
         */
        static void applyPlayback( GameObjectManager* pManager, const SequenceAsset& asset, const SequencePlaybackStep& step, const SequenceBindingView& bindings, Subscription& inoutCameraCut,
                                   vector<const SequenceTrackItem*>* pOutListCrossedEvent = nullptr );
        /** @brief 바인딩 @p bindingID 가 묶인 살아 있는 오브젝트입니다. 관리자가 없거나 묶이지 않았거나 지워졌으면 nullptr 입니다. 재생 · 미리보기 · 에디터의 키 찍기가 같은 규칙을 쓴다. */
        static GameObject* findTarget( GameObjectManager* pManager, const SequenceBindingView& bindings, uint32 bindingID );
        /**
         * @brief 재생에 필요한 바인딩 가운데 씬에 묶이지 않은 것을 @p outListBindingID 에 채웁니다(스폰 바인딩과 대상이 없어도 되는 항목은 빼고).
         * @details 재생이 시작 전에 부른다 — 묶이지 않은 채 틀면 클립 · 키가 조용히 아무것도 몰지 않는다(이름 찾기로 돌아가는 길은 없다).
         */
        static void collectUnboundBindings( GameObjectManager* pManager, const SequenceAsset& asset, const SequenceBindingView& bindings, vector<uint32>& outListBindingID );
        /**
         * @brief 프로퍼티 트랙의 `<컴포넌트>.<경로>` 를 대상에서 찾아 지금 값을 읽습니다(`Component::readAnimatedValue`).
         * @param outPath 컴포넌트 이름 뒤의 경로입니다(트랙 글을 가리킨다).
         */
        [[nodiscard]] static bool readProperty( GameObject* pTarget, const SequenceKeyTrack& track, Component*& pOutComponent, string_view& outPath, AnimatedValue& outValue );
        /** @brief 프로퍼티 트랙 대상의 덮어쓰기를 지웁니다(`AnimatedValue::_bUnset`). */
        static void clearProperty( GameObject* pTarget, const SequenceKeyTrack& track );
        /**
         * @brief 키 트랙 대상의 지금 값을 채널 순서로 읽습니다(트랜스폼은 로컬 이동, 회전(라디안), 크기이고, 리그 슬롯은 가중치, 프로퍼티는 그 값, 렌즈는 화각 · 초점 · 조리개 · 시프트입니다).
         * @details 에디터의 키 찍기(지금 상태를 키로)와 재생 전 상태 기억(`captureRestoreState`)이 같은 읽기를 쓴다. 값은 float64 다 — 프로퍼티(int32 · int64 · float64)를
         *          되돌릴 때 float32 로 줄이면 2^24 위 정수가 반올림된다. 키는 float32 라 키를 찍는 쪽이 줄인다.
         * @return 대상, 컴포넌트, 숫자 프로퍼티를 찾지 못하거나 @p valueCapacity 가 채널 수보다 작으면 false 입니다.
         */
        [[nodiscard]] static bool readTrackValues( GameObject* pTarget, const SequenceKeyTrack& track, float64* pOutArrValue, uint32 valueCapacity );
        /** @brief `readTrackValues` 가 읽은 값을 대상에 그대로 씁니다(되돌리기). 채널 수는 트랙 종류입니다. 대상 · 컴포넌트가 없으면 아무것도 하지 않습니다. */
        static void writeTrackValues( GameObject* pTarget, const SequenceKeyTrack& track, const float64* pArrValue );
        /**
         * @brief 리그 슬롯 트랙의 @p frame 가중치입니다(0..1 로 자른다). 키가 없으면 1(슬롯을 정하지 않은 것과 같다)입니다.
         * @details 언리얼 Control Rig 트랙의 가중치 커브, 유니티 Animation Rigging 의 Rig Weight 키에 해당한다.
         */
        static float32 sampleRigSlotWeight( const SequenceKeyTrack& track, float32 frame );
        /**
         * @brief 스폰 항목(`SequenceItemType::Spawn`)을 @p frame 에 맞춥니다 — 구간 시작 `getPrerollFrames` 프레임 앞부터 프리팹을 꺼 둔 채 스폰하고, 구간 동안 켜고, 구간(끝)이 지나거나 되감아
         *        창을 벗어나면 지웁니다. 스폰한 오브젝트는 @p inoutListSpawned 가 기억하고 그 항목의 바인딩이 된다(`SequenceBindingView`). 오브젝트 이름은 바인딩 이름이다.
         * @details 프리롤 동안 꺼 둔 채 두는 까닭: 프리팹의 메시 · 머티리얼 · 애니메이션 에셋이 읽히고 PSO 가 만들어져(`FrameRenderer` 가 씬의 머티리얼마다 만든다) 컷의 첫 프레임이
         *          튀지 않는다. 스폰은 컴포넌트 틱 중이면 상태가 틱 뒤에 채워지므로(`PrefabCache::spawn`) 끄기도 틱 뒤로 미룬다. 프리팹 캐시가 없는 매니저는 오류를 남기고 아무것도 하지 않는다.
         *          스폰은 @p spawner 의 파생(`Component::spawnChild`, 열쇠 = 항목 번호)이라 스냅샷에 실리지 않는다. 키 · 세이브를 복원하면 재생 진행에서 다시 세운다.
         */
        static void applySpawns( GameObjectManager* pManager, const SequenceAsset& asset, int32 frame, const Component& spawner, vector<SequenceSpawnedObject>& inoutListSpawned );
        /** @brief 시퀀스가 스폰한 오브젝트를 모두 지우고 목록을 비웁니다. 재생을 멈출 때 부릅니다. */
        static void releaseSpawns( GameObjectManager* pManager, vector<SequenceSpawnedObject>& inoutListSpawned );
        /**
         * @brief 구간 처리기가 있는 항목(애니메이션 · 소리 · 자막)을 @p frame 에 맞춥니다 — 구간에 들어가면 들어가기, 머무는 동안 머물기, 벗어나면 나가기를 부른다(`SequenceSpanHandler`).
         * @details 구간 상태는 @p inoutListSpan 이 쥔다(항목 번호로 찾는다). 대상이 필요한 항목인데 바인딩이 묶이지 않았으면 들어가지 않는다.
         *          구간은 상태다 — 지금 프레임이 안이면 들어가 있고 밖이면 나가 있다(방향 · 점프와 상관없이 바뀔 때 한 번). 한 갱신에 통째로 지나친 구간은 들어가지 않는다(언리얼 섹션 평가).
         *          @p pOutListEntered 가 있으면 이번에 들어간 항목을 더한다(재생 기록 `SequenceHistoryType::Span`).
         */
        static void applySpans( GameObjectManager* pManager, const SequenceAsset& asset, const SequenceBindingView& bindings, int32 frame, float32 framesPerSecond, float32 playRate,
                                vector<SequenceSpanState>& inoutListSpan, vector<const SequenceTrackItem*>* pOutListEntered = nullptr );
        /** @brief 들어가 있는 구간을 모두 나가고 목록을 비웁니다(멈춤 · 씬 나감 — 소리를 멈추고 애니메이션 덮어쓰기를 끈다). */
        static void releaseSpans( GameObjectManager* pManager, const SequenceAsset& asset, const SequenceBindingView& bindings, float32 framesPerSecond, float32 playRate,
                                  vector<SequenceSpanState>& inoutListSpan );
        /**
         * @brief 시퀀스 @p frames 프레임이 벽시계로 걸리는 시간입니다(÷ fps ÷ |속도|). 2 배속이면 반이다.
         * @details 자막이 보이는 시간과 카메라 신호의 초 칸(대기 뷰까지 남은 시간 · 흔들림 길이 · 컷 사이 섞임)이 모두 이 한 식으로 바꾼다. fps > 0, 속도 ≠ 0 이어야 한다(단언).
         */
        [[nodiscard]] static Duration toWallSeconds( int32 frames, float32 framesPerSecond, float32 playRate );
        /** @brief 재생 전 상태(클립 대상의 활성 · 키 트랙 대상의 값)를 @p outListRestore 에 채웁니다(`SequenceFinishPolicy::RestoreState`). 묶이지 않은 대상은 건너뛴다. */
        static void captureRestoreState( GameObjectManager* pManager, const SequenceAsset& asset, const SequenceBindingView& bindings, vector<SequenceRestoreEntry>& outListRestore );
        /** @brief `captureRestoreState` 가 기억한 상태로 대상을 되돌립니다(기억한 순서의 반대로 — 같은 대상의 두 기록은 처음 값이 남는다). */
        static void applyRestoreState( GameObjectManager* pManager, const SequenceAsset& asset, const SequenceBindingView& bindings, const vector<SequenceRestoreEntry>& listRestore );
        /**
         * @brief 플레이어의 갱신 하나 동안의 카메라 신호를 @p outListSignal 에 덧붙입니다.
         * @details 순서는 컷 바뀜, 시네마틱 시작 · 끝, 대기 뷰, 흔들림이다(구간이 둘이면 구간마다). 듣는 쪽은 컷의 프리셋을 먼저 켜고 그 위에 게임 화면에서 섞는다.
         *          앞에 덮던 컷은 시작 갱신이면 없고, 아니면 갱신 전 프레임의 컷이다 — 구간이 둘이면 첫 구간 끝의 컷을 지나 이어진다(같은 컷이 끝과 처음을 덮으면 시네마틱이 끊기지 않는다).
         *          대기 뷰는 정방향 구간만(곧 볼 컷은 앞으로 갈 때의 말이다), 흔들림은 양방향으로 시작 문턱을 지날 때 낸다. 점프 갱신은 컷만 견준다.
         */
        static void collectPlaybackCameraSignals( const SequenceAsset& asset, const SequencePlaybackStep& step, vector<SequenceCameraSignal>& outListSignal );

    private:
        /** @brief 구간 @p segment 에서 문턱을 넘은 이벤트를 @p pOutListCrossedEvent 에 덧붙입니다(비우지 않는다). */
        static void appendCrossedEvents( const SequenceAsset& asset, const PlaybackSegment<int32>& segment, vector<const SequenceTrackItem*>* pOutListCrossedEvent );
        /** @brief 덮는 컷이 @p pPreviousCut 에서 @p pCut 으로 바뀐 신호(컷 바뀜 · 시네마틱 시작 · 끝)를 덧붙입니다. @p bForward 는 컷 사이 섞임에 구간 머리 · 꼬리 중 어느 쪽을 쓸지입니다. */
        static void appendCutSignals( const SequenceAsset& asset, const SequenceTrackItem* pCut, const SequenceTrackItem* pPreviousCut, bool bForward,
                                      vector<SequenceCameraSignal>& outListSignal );
        /** @brief 구간 @p segment 에서 문턱을 넘은 대기 뷰 · 흔들림 신호를 덧붙입니다. */
        static void appendCrossingSignals( const SequenceAsset& asset, const PlaybackSegment<int32>& segment, vector<SequenceCameraSignal>& outListSignal );
    };
} // namespace sw
