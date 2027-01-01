/**
 * @file SkeletalAnimatorComponent.h
 * @brief 스켈레탈 애니메이터입니다. 그래프(상태 기계) 인스턴스, 파라미터, 레이어, 동기 그룹, 루트 모션, 시퀀서 덮어쓰기 슬롯을 가집니다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Identity/IDAllocator.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Duration.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"
#include "Engine/Animation/Graph/AnimationGraphPlayer.h"
#include "Engine/Animation/IAnimationNotifyListener.h"
#include "Engine/Animation/Scene/AnimationLODState.h"
#include "Engine/Animation/Scene/AnimationPhaseTask.h"
#include "Engine/Animation/Skeletal/CurveAccumulator.h"
#include "Engine/Animation/Skeletal/IAnimationPoseNode.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/PoseInertializer.h"
#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetLoadOperation.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AnimationGraphAsset;
    class AnimationClip;
    class AnimationSet;
    class IRootMotionModifier;
    class SkeletalAnimatorComponent;

    /**
     * @struct AnimationLayerDef
     * @brief 코드가 더하는 레이어 하나의 서술입니다(`addLayer`). 마스크는 본 하나와 그 자손입니다(비었으면 모든 본).
     * @details 합치는 방법(`AnimationLayerBlend`)은 그래프 에셋 헤더에 있다. 데이터로 정하는 레이어(본 마스크 프리셋, 본별 가중치)는 그래프의 "layers" 다.
     *          칸이 상태 칸이라 애니메이터의 되살릴 값(`AnimationLayerPlayback`)에 그대로 실린다.
     */
    REFLECT()
    struct SW_API AnimationLayerDef
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        hashed_string _clipName;
        PROPERTY( RuntimeState )
        hashed_string _maskRootBone;
        PROPERTY( RuntimeState )
        float32 _weight{ 1.0f };
        PROPERTY( RuntimeState )
        AnimationLayerBlend _blend{ AnimationLayerBlend::Override };
        PROPERTY( RuntimeState )
        LoopMode _loopMode{ LoopMode::Loop }; ///< `PingPong` 은 `addLayer` 가 거절한다
        /** @brief 다시 시작(`restartLayer`)할 때 끊긴 레이어 포즈에서 이어 갈 inertialization 반감기입니다. 0 이면 즉시 새 포즈입니다(뒤에 두어 기존 집합 초기화가 그대로 맞습니다). */
        PROPERTY( RuntimeState, Units = s )
        Duration _halfLife{};
    };

    /**
     * @struct AnimationLayerPlayback
     * @brief 레이어 하나의 되살릴 값입니다. 코드 레이어는 서술 전부를, 그래프 레이어는 가중치만 쓴다. 클립 레이어는 `_playback._player` 를, 연결 레이어 슬롯은 채운 그래프의 상태를 싣는다.
     */
    REFLECT()
    struct SW_API AnimationLayerPlayback
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        AnimationLayerDef _desc;
        PROPERTY( RuntimeState )
        AnimationGraphPlayerState _playback;
    };

    /**
     * @struct AnimationLinkedLayerBinding
     * @brief 그래프의 연결 레이어 슬롯(`<layer slot>`) 하나를 그래프 파일로 채우는 줄입니다. 언리얼 Linked Anim Layers 의 Link Anim Class Layers 에 해당합니다.
     */
    REFLECT()
    struct SW_API AnimationLinkedLayerBinding
    {
        REFLECT_BODY();

        PROPERTY( InheritKey, Tooltip = "Layer slot the animation graph declares" )
        string _slot;
        PROPERTY( Tooltip = "Graph whose pose fills the slot; its clip names come from this animator's set" )
        AssetRef<AnimationGraphAsset> _graphPath;
    };

    /**
     * @class PendingClipLoads
     * @brief 시작 때 비동기로 요청한 클립과, 그것을 기다리는 동안 미룬 재생입니다. 다 읽혔을 때 무엇을 틀지(코드가 미룬 `play` 가 시작 상태를 이긴다)를 정합니다.
     * @details 클립 표와 그래프는 모른다 — 이름과 경로를 받아 읽기만 걸고, 읽힌 것은 `takeFinished` 로 넘긴다.
     */
    class SW_API PendingClipLoads
    {
    public:
        /** @brief 요청한 클립 하나입니다. */
        struct Request
        {
            hashed_string                    _clipName;
            SharedAssetHandle<AnimationClip> _load;
        };

        /** @brief 기다리는 동안 미룬 `play` 하나입니다. */
        struct DeferredPlay
        {
            hashed_string _stateName{};
            Duration      _blend{};
            LoopMode      _loopMode{ LoopMode::Loop };
        };

        PendingClipLoads();

        /** @brief 요청한 클립을 기다리는 중이면 true 입니다. */
        bool isWaiting() const { return _bWaiting == SW_TRUE; }
        /** @brief @p clipName 을 이미 요청했으면 true 입니다. */
        bool contains( const hashed_string& clipName ) const;
        /** @brief 클립 파일 하나를 비동기로 요청합니다. */
        void request( const hashed_string& clipName, string_view clipPath );
        /** @brief 요청한 것이 있으면 기다리기 시작하고 true 입니다. */
        [[nodiscard]] bool startWaiting();
        /** @brief 아직 읽는 중인 클립이 있으면 true 입니다. */
        bool isAnyLoading() const;
        /** @brief 기다리기를 끝내고 요청을 넘깁니다. 못 읽은 클립은 비어 있습니다. */
        [[nodiscard]] vector<Request> takeFinished();
        /** @brief 요청을 버리고 기다리기를 끝냅니다. 기다리는 중이었으면 true 이고, 미룬 재생은 남습니다. */
        bool cancel();

        /** @brief 다 읽히면 할 재생을 정합니다. 뒤에 부른 것이 이깁니다. */
        void deferPlay( const hashed_string& stateName, LoopMode loopMode, Duration blendSeconds );
        /** @brief 다 읽히면 시작 상태를 틀지 정합니다. */
        void setStartPending( bool bPending ) { _bStartPending = bPending ? SW_TRUE : SW_FALSE; }
        /** @brief 미룬 재생을 꺼냅니다. 있으면 시작 상태는 틀지 않습니다. */
        [[nodiscard]] optional<DeferredPlay> takeDeferredPlay();
        /** @brief 시작 상태를 틀 차례면 true 이고, 그 표시를 지웁니다. */
        [[nodiscard]] bool takeStartPending();

    private:
        vector<Request>        _listRequest;
        optional<DeferredPlay> _deferredPlay;
        uint8                  _bWaiting      : 1;
        uint8                  _bStartPending : 1;
        [[maybe_unused]] uint8 _reserved      : 6;
    };

    /**
     * @class AnimationClipTable
     * @brief 이름 → 클립 표입니다. 애니메이션 셋에서 읽은 클립, 코드가 건 클립, 클립마다의 트랙 → 본 표를 함께 가집니다.
     * @details 트랙 → 본 표의 키는 클립 주소다. 풀린 옛 클립의 자리에 새 클립이 서면 옛 표를 읽게 되므로, 클립을 바꾸거나 버리는 길(`assign` · `clearClips`)이 트랙 표를 함께 버린다.
     */
    REFLECT( DevReflect )
    class SW_API AnimationClipTable
    {
    public:
        REFLECT_BODY( DevReflect );

        AnimationClipTable();

        /** @brief 셋 @p setPath 와 덮는 셋(`setOverrides`)을 다시 읽습니다. 비었으면 놓습니다. 이미 읽은 클립은 그대로입니다. */
        void loadSet( const AssetRef<AnimationSet>& setPath );
        /** @brief 셋 위에 덮을 셋들을 정합니다(뒤가 이긴다). 다음 `loadSet` 이 읽습니다. 지금과 같으면 false 입니다. */
        // shortcut: 덮는 셋 파일을 고치면 이미 읽은 클립은 다시 낄 때까지 옛 파일이다(개발 중에만), 핫 리로드로 장비 셋을 맞춰 보게 되면 에셋 칸 알림(`onPropertyChanged`)에 잇는다.
        [[nodiscard]] bool setOverrides( vector<hashed_string>&& listSetPath );
        /** @brief 셋에서 읽은 클립을 모두 버립니다. 코드가 건 클립(`assignRuntimeClip`)은 다음 `load` 가 다시 낸다. */
        void clearClips();
        /** @brief 클립 @p clipName 을 표에서 찾고, 없으면 셋(@p setPath, 아직 안 읽었으면 먼저 읽는다)이 정한 파일을 그 자리에서 읽습니다. 못 찾으면 nullptr 입니다. */
        const SharedAssetRef<AnimationClip>* load( const hashed_string& clipName, const AssetRef<AnimationSet>& setPath );
        /** @brief 비동기로 읽은 클립을 넣습니다. 그 사이 같은 이름이 걸렸으면 먼저 건 것이 남습니다. */
        void add( const hashed_string& clipName, shared_ptr<const AnimationClip> clip );
        /** @brief @p clipName 을 @p clip 으로 바꿉니다. 옛 클립을 포인터로 쥔 플레이어는 부르는 쪽이 먼저 멈춥니다. */
        void assign( const hashed_string& clipName, const SharedAssetRef<AnimationClip>& clip );
        /** @brief 코드가 지은 클립을 겁니다(`assign` + 셋을 다시 걸어도 남는다). */
        void assignRuntimeClip( const hashed_string& clipName, const SharedAssetRef<AnimationClip>& clip );
        /** @brief 클립의 트랙에서 본으로 가는 표입니다. 처음 쓸 때 만들고, 스켈레톤의 내용이 바뀌면 모두 다시 만듭니다. */
        const vector<optional<uint32>>& getOrCreateTrackMap( const AnimationClip& clip, const Skeleton& skeleton );

        /** @brief 셋을 읽지 않고도 낼 수 있는 클립이면(읽어 두었거나 코드가 걸었다) true 입니다. */
        bool contains( const hashed_string& clipName ) const;
        /** @brief 읽어 둔 클립입니다. 없으면 nullptr 입니다(워커가 부른다 — 읽지 않는다). */
        const AnimationClip* findClip( const hashed_string& clipName ) const;
        /** @brief 표의 클립 @p pClip 을 소유 포인터로 냅니다. 표에 없으면 비어 있습니다. */
        shared_ptr<const AnimationClip> findSnapshot( const AnimationClip* pClip ) const;
        /** @brief @p pClip 의 표 이름입니다(진단 표시). @p preferredName 이 그 클립이면 그 이름이고(같은 파일을 여러 이름이 쓸 수 있다), 표에 없으면 클립 파일의 이름입니다. */
        hashed_string findClipName( const AnimationClip& clip, const hashed_string& preferredName ) const;
        /**
         * @brief 클립 이름에서 파일 경로를 찾습니다(덮는 셋의 표, 없으면 셋의 표). 어느 셋에도 없으면 빈 글입니다 — 노드 이름이 클립이 아닌 상태가 있다.
         * @details 시퀀서 애니메이션 구간도 이 규칙으로 클립을 푼다 — 가져온 클립 파일은 내용 해시 이름이라 손으로 적는 시퀀스는 셋의 클립 이름을 쓴다.
         */
        string makeClipPath( const hashed_string& clipName ) const;

    private:
        SharedAssetRef<AnimationSet>         _set;
        vector<SharedAssetRef<AnimationSet>> _listOverrideSet; ///< 읽은 덮는 셋(`_listOverridePath` 의 차례, 못 읽은 것은 빠진다)
        PROPERTY( NoSave )
        vector<hashed_string> _listOverridePath;
        PROPERTY( NoSave )
        unordered_map<hashed_string, SharedAssetRef<AnimationClip>> _mapClip;
        PROPERTY( NoSave )
        unordered_map<hashed_string, SharedAssetRef<AnimationClip>> _mapRuntimeClip; ///< 코드가 건 클립이다. 셋을 다시 걸면 `_mapClip` 은 비우므로 따로 둔다
        PROPERTY( NoSave )
        unordered_map<const AnimationClip*, vector<optional<uint32>>> _mapTrackToBone;
        IdentityToken                                                 _trackMapSkeletonID; ///< `_mapTrackToBone` 을 지은 스켈레톤의 내용 토큰(`Skeleton::getContentID`)
    };

    /**
     * @class SequencerOverrideStack
     * @brief 열린 시퀀서 덮어쓰기 자리들입니다(연 순서). 자리마다 클립 · 시각 · 가중치를 들고, 구독을 놓으면 그 자리만 빠집니다.
     */
    class SW_API SequencerOverrideStack
    {
    public:
        /** @brief 덮어쓰기 자리 하나입니다. */
        struct Entry
        {
            SharedAssetRef<AnimationClip> _clip{};
            uint64                        _overrideID{ 0 };
            float32                       _time{ 0.0f };
            float32                       _weight{ 0.0f };
        };

        /** @brief @p onReleased 는 자리의 구독이 풀릴 때 불립니다. 받는 쪽이 `close` 를 부르고 자기 포즈를 다시 만들게 합니다. */
        explicit SequencerOverrideStack( Subscription::Target<uint64>::ReleaseFunction onReleased );

        [[nodiscard]] Subscription open( uint64& outOverrideID );
        void                       close( uint64 overrideID );
        /** @brief 자리의 값을 정합니다. 구독을 놓은 자리면 아무것도 하지 않고 false 입니다. */
        bool set( uint64 overrideID, const SharedAssetRef<AnimationClip>& clip, float32 time, float32 weight );
        /** @brief 지금 섞는 자리(가중치가 0 보다 큰 것)가 있으면 true 입니다. */
        bool                 isBlending() const;
        const vector<Entry>& getEntries() const { return _listEntry; }

    private:
        vector<Entry>                _listEntry;
        Subscription::Target<uint64> _subscriptionTarget;
        IDAllocator<uint64>          _overrideIDAllocator;
    };

    /**
     * @class SkeletalAnimatorComponent
     * @brief 같은 오브젝트의 `SkeletalMeshComponent`(유닛)에 단계 작업으로 붙어 포즈를 냅니다. 자기 onTick 에서 평가하지 않습니다.
     * @details - 클립: 상태 이름이 곧 클립 이름이고, 파일은 `_animationSetPath` 의 셋이 정합니다(`AnimationSet` — 임포트가 모델 옆에 쓰고, 묶음을 섞는 셋은 손으로 쓴다).
     *            이름에 '/' 가 있으면 클립 파일의 콘텐츠 경로(확장자 없이)다 — 미리보기 창이 고른 파일 하나를 재생할 때 쓴다.
     *          - 그래프: `_animationGraphPath` 의 노드가 상태, 링크가 전이입니다(`AnimationGraphPlayer`). 그래프가 없으면 `play( 이름 )` 이 바로 재생합니다.
     *          - 연결 레이어: 그래프의 `<layer slot>` 을 `_listLinkedLayer` 의 그래프로 채웁니다(언리얼 Linked Anim Layers). 채운 그래프는 자기 상태 기계로 돌고, 파라미터와 셋은 이 애니메이터의 것을 함께 씁니다.
     *            같은 트리거를 주 그래프와 함께 쓰면 먼저 도는 주 그래프가 끕니다. 언리얼은 인스턴스가 따로 변수를 들지만, 여기는 게임 코드가 레이어를 몰라도 되도록 한 벌로 둡니다.
     *          - 단계: 시간(상태 기계, 알림, 루트 모션, 커브. 매 프레임) → 기본 포즈(샘플, 크로스페이드, 레이어, 시퀀서 덮어쓰기. LOD 가
     *            허락한 프레임) → 게임 스레드에서 루트 모션을 오브젝트 트랜스폼에 씁니다.
     *          - 되살리기: 파라미터와 재생 상태(상태 이름 · 슬롯 시각 · 페이드 · 레이어)가 상태 칸이라 리플레이 키 · 세이브 · 핫 리로드 뒤 그 자리에서 이어 갑니다(`restorePlayback`).
     *          - 루트 모션: `_bExtractRootMotion` 이면 클립의 루트 모션 트랙 움직임을 오브젝트에 옮기고, 그 본은 클립 시작 위치에 고정합니다.
     *            옮기기 전에 고치는 쪽(`IRootMotionModifier`. 모션 워핑)이 월드 이동과 회전을 바꿀 수 있고, 같은 오브젝트에 캐릭터 컨트롤러가 있으면
     *            이동은 컨트롤러가 질의로 처리합니다(`_bRootMotionThroughController`. 중력은 컨트롤러가 더합니다). 회전은 트랜스폼에 씁니다.
     */
    REFLECT( Category = "Animation 3D", DisplayName = "Skeletal Animator Component", Tooltip = "Plays skeletal clips and an animation graph on the sibling skeletal mesh", Meta = "Icon=Animation" )
    class SW_API SkeletalAnimatorComponent : public Component
    {

    public:
        REFLECT_BODY();

        /** @brief 재생 상태 칸을 코덱 상태로도 싣는다(`StateIO::reflected`). 받은 애니메이터는 시작에서 그 값을 열고 시작 상태를 틀지 않는다. 주인이 다시 세우는 파생 몸(사격장 적)도 몸 바이트로 같은 코덱을 탄다. */
        static constexpr bool kStateBytesRoot = true;

        explicit SkeletalAnimatorComponent( GameObject& owner );
        ~SkeletalAnimatorComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        SW_DECLARE_STATE_IO( StateReadMode::OrRevert );
        /** @brief 받은 상태는 `onBeginPlay` 가 그래프를 읽기 전에 연다. 시작 뒤에 받은 상태(풀에서 다시 쓰는 파생 몸)는 `onStateApplied` 가 그 자리에서 되돌린다. */
        SW_DEFERRED_STATE_RESTORE( _restore );
        /** @brief 시작 뒤에 받은 재생 상태로 플레이어 · 레이어를 되돌립니다. 클립을 읽는 중이면 읽힌 뒤에 한다. 시작 안에서 연 상태는 시작이 그래프를 지은 뒤 되돌린다. */
        void onStateApplied( bool bRestored ) override;
        void onPropertyChanged( PropertyName propertyName ) override;
        /**
         * @brief 풀 반환: 게임플레이가 쓴 파라미터(`Dead` · 트리거)와 코드 레이어(맞음 움찔)를 걷고 시작 상태(`_initialState`)부터 다시 재생합니다(지난 포즈에서 섞지 않는다).
         * @details 시작 전(갓 스폰)이면 파라미터 · 레이어만 비운다 — 시작 상태는 `onBeginPlay` 가 튼다. 클립을 읽는 중이면 읽힌 뒤 시작 상태를 튼다(`PendingClipLoads::setStartPending`).
         */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;

        /**
         * @brief 상태(또는 그래프 밖 클립)를 기본 섞기 길이(`_blend`)로 재생합니다. 클립을 찾았으면 true 입니다(`crossfade` 와 같다).
         */
        FUNCTION( Category = "Playback", DevCommand )
        bool play( const hashed_string& stateName, LoopMode loopMode = LoopMode::Loop );
        /**
         * @brief 상태(또는 그래프 밖 클립)로 @p blendSeconds 동안 섞으며 넘어갑니다. 0 이면 바로 바꿉니다. 클립을 찾았으면 true 입니다(유니티 `Animator.CrossFade` 자리).
         * @details 시작 때 요청한 클립을 아직 읽는 중이면(`isWaitingForAnimationAssets`) 재생을 미루고 true 를 반환한다 — 다 읽히면 그때 재생하고, 클립이 없으면 그때 오류를 남긴다.
         */
        bool crossfade( const hashed_string& stateName, LoopMode loopMode, Duration blendSeconds );
        FUNCTION( Category = "Playback", DisplayName = "Stop", CallInEditor )
        void stop();
        /** @brief 애니메이션 셋(교체표)을 바꿉니다. 재생 중이던 상태 · 위상과 코드 레이어는 새 셋의 같은 이름 클립으로 잇습니다. 새 셋에 그 이름이 없으면 오류를 남깁니다. */
        void          setAnimationSetPath( string_view path );
        const string& getAnimationSetPath() const { return _animationSetPath.path(); }
        /**
         * @brief 애니메이션 셋 위에 @p listSetPath 를 덮습니다(뒤가 이긴다). 덮는 셋에 있는 이름만 그 클립으로 바뀌고 나머지는 셋의 것이다. 비우면 셋 그대로입니다.
         * @details 유니티 AnimatorOverrideController 처럼 상태 기계는 그대로 두고 클립만 바꾼다 — 든 무기의 걷기 · 공격 자세. 재생 중이던 상태는 `setAnimationSetPath` 와 같이 잇는다.
         *          시작 전에 부르면 시작이 함께 읽는다. 저장하지 않는다(거는 쪽이 다시 건다).
         */
        void setAnimationSetOverrides( vector<hashed_string>&& listSetPath );
        /** @brief 시작 상태를 바꿉니다(다음 시작부터). */
        void setInitialState( string_view stateName ) { _initialState = string{ stateName }; }
        /** @brief 시작 상태를 이 시각(초)부터 재생합니다(다음 시작부터 적용하며, 군중이 모두 같은 프레임으로 시작하지 않게 합니다). */
        void setInitialTime( float32 seconds ) { _initialTime = seconds > 0.0f ? seconds : 0.0f; }
        /**
         * @brief 재생 중인 클립(현재 슬롯)의 시각을 @p seconds 로 옮깁니다(네트워크 따라잡기, 프레임 지정). 건너뛴 구간의 알림은 울리지 않습니다.
         * @return 재생 중인 것이 없거나, @p seconds 가 유한하지 않거나 음수이거나 클립 길이를 넘으면 오류를 남기고 false 입니다(자르지 않으며 시각은 그대로입니다).
         */
        [[nodiscard]] bool seekCurrentTime( float32 seconds );
        /** @brief 셋의 클립 @p clipName 을 미리 읽어 둡니다(게임 스레드). 워커의 전이는 읽어 둔 클립만 찾습니다. 클립 이름은 셋의 이름뿐이다(경로는 `preloadClipFile`). */
        bool preloadClip( const hashed_string& clipName );
        /**
         * @brief 셋을 거치지 않고 클립 파일 @p clipAssetID 를 이름 @p clipName 으로 읽어 둡니다(에디터 클립 미리보기가 고른 파일). 그 뒤 `crossfade( clipName )` 이 이 클립을 튼다.
         * @details 이름과 경로를 글 모양(`/` 가 있는지)으로 가르지 않으려고 입구를 나눈다 — 셋 이름은 `preloadClip`, 파일은 이 함수다(언리얼은 시퀀스 에셋을 직접, 슬롯은 이름으로 튼다).
         */
        bool preloadClipFile( const hashed_string& clipName, const AssetID& clipAssetID );
        /** @brief 코드가 지은 클립을 @p clipName 으로 겁니다(파일이 없는 2D 골격 `PlanarSkinComponent`). 셋을 다시 읽어도 남습니다. 저장되지 않습니다. */
        void setClip( const hashed_string& clipName, shared_ptr<const AnimationClip> clip );
        /**
         * @brief 시작 때 요청한 클립(그래프가 이름 붙인 것과 시작 상태)을 아직 읽는 중이면 true 입니다. 그동안 유닛은 그리지 않고(캐릭터는 애니메이션이 준비된 뒤
         *        나타난다), 다 읽히면 그래프를 짓고 미뤄 둔 시작 재생을 합니다(씬 프레임의 도착 단계, `SkeletalMeshComponent::pollReadyToAppear`).
         * @details 시작(`onBeginPlay`)만 비동기다 — 스폰이 디스크를 기다리지 않게. 코드가 부르는 세터(`setAnimationSetPath`)는 그 자리에서 읽는다(동기 API).
         *          그래프에 없고 이름으로 트는 클립은 셋이 읽힐 때 함께 읽혀 셋이 쥔다(`AnimationSet`) — 트는 프레임에 파일을 읽지 않는다.
         */
        bool isWaitingForAnimationAssets() const { return _clipLoads.isWaiting(); }

        /** @brief 상태 기계 파라미터입니다. 키는 그래프가 선언하고(시작 때 그래프를 읽으며 정한다) 게임 코드가 틱에서 형식 키로 씁니다. */
        AnimationParameterSet& getParameters() { return _parameters; }
        /** @brief 그래프 플레이어(현재 상태, 재생)를 반환합니다. */
        const AnimationGraphPlayer& getGraphPlayer() const { return _mainGraph.getGraphPlayer(); }
        /** @brief 주 그래프에서 지금 재생 중인 슬롯(현재 · 페이드 중인 다음)의 블렌드 스페이스가 샘플하는 표본 수의 합입니다(감시 값 `Animation.BlendSpaceActiveSamples`). 재생하지 않는 상태는 세지 않습니다. */
        uint32 countActiveBlendSpaceSamples() const;
        /** @brief 현재 상태 이름을 반환합니다. */
        const hashed_string& getCurrentStateName() const { return _mainGraph.getGraphPlayer().getCurrentStateName(); }

        /** @brief 레이어를 더하고 그 인덱스를 반환합니다. 클립을 못 찾으면 오류를 남기고 이유를 돌려줍니다. */
        [[nodiscard]] expected<uint32> addLayer( const AnimationLayerDef& desc );
        /** @brief 레이어 가중치를 바꿉니다. */
        void setLayerWeight( uint32 layerIndex, float32 weight );
        /** @brief 레이어 클립을 처음부터 다시 재생합니다(맞음 움찔처럼 한 번 도는 가산 레이어). */
        void restartLayer( uint32 layerIndex );

        /**
         * @brief 시퀀서 덮어쓰기 자리를 하나 엽니다. 돌려준 구독을 쥔 동안 산다 — 놓으면 그 자리만 사라지고 다른 시퀀스 · 겹친 구간의 자리는 그대로다.
         * @details 자리가 하나뿐이면 먼저 끝난 구간이 뒤 구간의 덮어쓰기를 지워 한 프레임 그래프 자세가 비친다. 언리얼 시퀀서는 구간마다 평가 항목을 따로 두고 가중치로 섞는다.
         */
        [[nodiscard]] Subscription openSequencerOverride( uint64& outOverrideID );
        /**
         * @brief 자리 @p overrideID 의 클립과 시간을 정합니다. 그래프 결과 위에 연 순서대로 @p weight 만큼 섞습니다. 시간은 시퀀서가 진행시킵니다.
         * @param clip nullptr 이거나 weight 가 0 이면 그 자리는 섞지 않습니다.
         */
        void setSequencerOverride( uint64 overrideID, const SharedAssetRef<AnimationClip>& clip, float32 time, float32 weight );

        /** @brief 알림을 받는 쪽을 등록합니다(소유하지 않으며, nullptr 이면 해제합니다). 매 평가 프레임의 게임 스레드 마무리에서 루트 모션 적용 전에 불립니다. */
        void setNotifyListener( IAnimationNotifyListener* pListener ) { _notifyDispatch.setListener( pListener ); }
        /** @brief 등록된 알림 수신자를 반환합니다. */
        IAnimationNotifyListener* getNotifyListener() const { return _notifyDispatch.getListener(); }
        /**
         * @brief 루트 모션을 옮기기 전에 고치는 쪽을 등록하고 그 구독을 돌려줍니다(소유하지 않는다). 등록한 순서대로 불립니다.
         * @details 고치는 쪽이 구독을 들고, 놓으면 빠집니다. 애니메이터가 먼저 사라지면 구독은 무효가 됩니다. nullptr 이면 빈 구독입니다.
         */
        [[nodiscard]] Subscription registerRootMotionModifier( IRootMotionModifier* pModifier );
        /** @brief 재생 속도 배율을 반환합니다. */
        float32 getPlayRate() const { return _playRate; }
        /** @brief 지금 상태의 재생 시각(초)입니다(에디터 미리보기의 문지르기 막대가 읽는다). */
        float32 getStateTime() const { return _mainGraph.getGraphPlayer().getPlayer().getCurrentTime(); }
        /** @brief 이번 프레임의 커브 값입니다. 없는 커브는 0 입니다. */
        float32 getCurveValue( const hashed_string& curveName ) const;
        /** @brief 재생 속도 배율을 정합니다. */
        void setPlayRate( float32 rate ) { _playRate = rate > 0.0f ? rate : 0.0f; }

        /** @brief 지금 할 일이 있으면(재생 중, 레이어, 시퀀서 덮어쓰기) true 입니다. */
        bool isAnimationActive() const;
        /** @brief 읽어 둔 클립의 표입니다(클립 찾기, 이름 → 파일 경로). */
        const AnimationClipTable& getClipTable() const { return _clipTable; }

    private:
        /**
         * @class BlendSpaceState
         * @brief 그래프의 블렌드 스페이스 상태(노드의 "blend_space") 하나를 재생할 것으로 냅니다. 애니메이터가 노드마다 하나 가지고 상태 기계에 넘깁니다.
         * @details 시간은 표본 길이를 가중치로 평균한 한 바퀴(`BlendSpace::computeBlendedLength`) 위에서 흐르고, 표본 클립은 같은 위상(정규화 시간)으로 샘플한다.
         *          가중치는 매 시간 단계 앞에서 축 파라미터로 다시 구한다(`updateWeights`). 길이가 바뀌면 애니메이터가 현재 슬롯의 위상을 지킨다.
         *          표본 클립의 알림은 데이터("notify", `AnimationBlendSpaceNotifyMode`)가 고른 표본에서 낸다. 출처는 표본 클립이라 받는 쪽은 클립 하나를 재생할 때와
         *          같은 규칙으로 구간 알림을 닫는다 — 그래서 애니메이터는 알림을 내는 표본 클립을 재생 중 목록(`appendNotifySources`)에 함께 넣는다.
         */
        class SW_API BlendSpaceState final : public IAnimationPlayable
        {
        public:
            /**
             * @brief @p listClip 은 표본 순서의 클립이고 모두 있어야 합니다(빌린 포인터, `AnimationClipTable` 이 소유).
             * @param maxLODGrade 모든 표본을 섞는 가장 높은 LOD 등급(그래프 노드의 "max_lod")입니다. 넘으면 가장 무거운 표본 하나로 접습니다(비면 항상 섞는다).
             */
            BlendSpaceState( const hashed_string& stateName, const AnimationGraphBlendSpaceDef& def, vector<const AnimationClip*>&& listClip, optional<int32> maxLODGrade );

            float32  getPlayLength() const override { return _playLength; }
            LoopMode getDefaultLoopMode() const override { return LoopMode::Loop; }
            /** @brief 알림을 내는 표본마다 걸음을 그 클립의 시각으로 옮겨 그 클립의 알림을 냅니다(가중치는 @p weight × 표본 가중치). */
            void collectFiredNotifies( const AnimationTimeStep& step, float32 weight, vector<AnimationFiredNotify>& outListFired ) const override;
            /** @brief 지금 알림을 내는 표본 클립을 @p inoutListPlayable 에 덧붙입니다(알림의 출처와 같은 집합). */
            void appendNotifySources( vector<const IAnimationPlayable*>& inoutListPlayable ) const;

            /** @brief 축 파라미터로 표본 가중치와 한 바퀴 길이를 다시 구합니다. LOD 가중치가 1 보다 작으면 가장 무거운 표본 쪽으로 접습니다(`BlendSpace::foldToHeaviest`). */
            void updateWeights( const AnimationParameterSet& parameters );
            /** @brief 유닛의 LOD 판정으로 섞는 가지의 LOD 가중치를 @p deltaSeconds 만큼 옮깁니다(시간 단계마다 한 번, `updateWeights` 앞). */
            void updateLODFade( const AnimationLODState& lodState, float32 deltaSeconds ) { _lodFade.update( lodState.isNodeOn( _maxLODGrade ), deltaSeconds, lodState._nodeFade ); }
            /** @brief 이 상태의 이름(그래프 노드 이름)입니다. */
            const hashed_string& getStateName() const { return _stateName; }
            uint32               getSampleCount() const { return static_cast<uint32>( _listClip.size() ); }
            const AnimationClip& getSampleClip( uint32 sampleIndex ) const { return *_listClip[sampleIndex]; }
            /** @brief 가중치가 0 보다 커서 샘플하는 표본 수입니다(삼각분할 2D 는 많아야 셋). */
            uint32 countActiveSamples() const;
            /** @brief 상태 시각 @p time(한 바퀴 위의 초)을 표본 클립의 시각으로 옮깁니다(같은 위상). */
            float32 computeSampleTime( uint32 sampleIndex, float32 time ) const;
            /** @brief 상태의 걸음 @p step 의 양 끝 시각을 표본 클립의 시각으로 옮깁니다(감긴 횟수는 그대로). */
            AnimationTimeStep computeSampleStep( uint32 sampleIndex, const AnimationTimeStep& step ) const;
            /** @brief 가중치가 0 보다 큰 표본마다 @p visit( 표본 번호, 가중치 ) 를 부릅니다. 포즈 샘플 · 루트 모션 · 커브가 같은 표본 집합을 본다. */
            template <typename TVisit>
            void forEachActiveSample( TVisit&& visit ) const
            {
                for ( uint32 sampleIndex = 0; sampleIndex < getSampleCount(); ++sampleIndex )
                {
                    if ( _listWeight[sampleIndex] > 0.0f )
                        visit( sampleIndex, _listWeight[sampleIndex] );
                }
            }

        private:
            /** @brief 표본 @p sampleIndex 가 지금 알림을 내는지 봅니다(데이터의 알림 방법과 가중치). */
            bool isNotifySample( uint32 sampleIndex ) const;

        private:
            hashed_string                      _stateName;
            const AnimationGraphBlendSpaceDef* _pDef; ///< 애니메이터의 그래프 노드 데이터다. 그래프를 다시 읽으면 상태도 다시 만든다
            vector<const AnimationClip*>       _listClip;
            vector<float32>                    _listLength;
            vector<float32>                    _listWeight;
            float32                            _playLength;
            optional<int32>                    _maxLODGrade; ///< 모든 표본을 섞는 가장 높은 LOD 등급(비면 항상)
            AnimationLODFade                   _lodFade;     ///< 섞는 가지의 LOD 가중치(0 이면 가장 무거운 표본 하나)
        };

        /**
         * @class GraphInstance
         * @brief 그래프 파일 하나의 실행 상태입니다. 읽은 데이터, 상태 기계, 그래프가 적은 재생할 것(블렌드 스페이스 상태 · 포즈 노드)을 가집니다. 주 그래프가 하나, 채운 연결 레이어 슬롯마다 하나입니다.
         * @details 상태 기계가 상태 이름을 재생할 것으로 해석하는 인터페이스를 이 객체가 구현한다(블렌드 스페이스 상태 → 포즈 노드 → 클립 표). 포즈 노드의 입력도 같은 길로 찾는다
         *          (`AnimationPoseNodeSet::rebuild`) — 앞에 지은 포즈 노드는 뒤 노드의 입력이 될 수 있다.
         *          상태 기계 · 레이어(`LayerState`)가 주소를 빌리므로 옮기지 않는다. 빌린 차례(플레이어 → 포즈 노드 → 블렌드 스페이스 상태 → 그래프 데이터)대로 놓는 일은 `release` 하나가 한다.
         */
        class GraphInstance final : public IAnimationPlayableSource
        {
        public:
            /** @brief @p clipTable 은 빌립니다(이 객체보다 오래 산다). @p slot 은 채운 연결 레이어 슬롯이고 주 그래프는 빈 이름입니다. */
            GraphInstance( AnimationClipTable& clipTable, const hashed_string& slot );
            GraphInstance( const GraphInstance& )            = delete;
            GraphInstance& operator=( const GraphInstance& ) = delete;

            /** @brief 그래프 파일을 다시 읽습니다. 옛 데이터를 빌린 것을 먼저 놓습니다. @p graphPath 가 비었으면 빈 그래프이고, 못 읽으면 빈 그래프로 남고 false 입니다. */
            [[nodiscard]] bool load( const AssetRef<AnimationGraphAsset>& graphPath );
            /**
             * @brief 노드의 클립(블렌드 스페이스면 표본, 포즈 노드면 입력)을 그 자리에서 읽고 블렌드 스페이스 상태와 포즈 노드를 다시 만듭니다. 상태 기계는 아직 서지 않습니다(`bindGraph`).
             * @return 표본 클립이 없는 블렌드 스페이스나 입력을 찾지 못한 포즈 노드가 있으면 오류를 남기고 모두 놓은 뒤 false 입니다.
             */
            [[nodiscard]] bool rebuild( const AssetRef<AnimationSet>& setPath, const AnimationParameterSet& parameters );
            /** @brief 다시 만든 그래프를 상태 기계에 겁니다. 노드가 없는 그래프면 걸지 않습니다(이름으로 바로 재생한다). */
            void bindGraph() { _player.setGraph( getGraph()._listNode.empty() ? nullptr : _pGraph.get() ); }
            /** @brief 상태 기계를 멈추고 재생할 것을 놓습니다. 읽은 데이터는 남습니다. */
            void release();
            /** @brief 블렌드 스페이스 가중치를 맞추고 상태 기계를 @p deltaSeconds 만큼 진행합니다. */
            void advance( float32 deltaSeconds, AnimationParameterSet& parameters, vector<AnimationFiredNotify>* pOutListFired );
            /** @brief 블렌드 스페이스 상태의 가중치를 파라미터로 다시 구합니다. 현재 슬롯의 상태는 길이가 바뀌어도 위상을 지킵니다. */
            void updateBlendSpaceWeights( const AnimationParameterSet& parameters );
            /** @brief 블렌드 스페이스 상태의 LOD 가중치를 @p deltaSeconds 만큼 옮깁니다. */
            void updateLODFades( const AnimationLODState& lodState, float32 deltaSeconds );

            const IAnimationPlayable* findPlayable( const hashed_string& name ) const override;
            /** @brief @p pPlayable 이 이 그래프의 블렌드 스페이스 상태면 그것을, 아니면 nullptr 을 반환합니다. */
            const BlendSpaceState* findBlendSpaceState( const IAnimationPlayable* pPlayable ) const;
            const hashed_string&   getSlot() const { return _slot; }
            const string&          getGraphPath() const { return _graphPath; }
            /** @brief 쥔 그래프입니다. 없으면 빈 그래프(노드 · 레이어 · 파라미터 없음)입니다. */
            const AnimationGraphAsset&  getGraph() const;
            AnimationGraphPlayer&       getGraphPlayer() { return _player; }
            const AnimationGraphPlayer& getGraphPlayer() const { return _player; }

        private:
            AnimationClipTable&                   _clipTable;
            hashed_string                         _slot;
            string                                _graphPath;
            shared_ptr<const AnimationGraphAsset> _pGraph; ///< 공유 캐시의 한 판. 상태 기계 · 블렌드 스페이스 상태가 노드 주소를 빌리므로 다시 받을 때까지 이 판을 쥔다
            AnimationGraphPlayer                  _player;
            vector<unique_ptr<BlendSpaceState>>   _listBlendSpace; ///< 상태 기계 · 포즈 노드가 포인터를 빌린다
            AnimationPoseNodeSet                  _poseNodes;      ///< 상태마다 인스턴스 하나(몽타주는 섹션 위치를 든다). 블렌드 스페이스 상태를 입력으로 빌리므로 뒤에 두어 먼저 사라지게 한다
        };

        // 유닛 단계 작업의 훅(`AnimationPhaseTaskTable`, `linkToUnit` 이 표를 짓는다). 상태 기계의 클립 해석은 `GraphInstance` 가 맡는다.
        AnimationPoseAccess getPoseAccess() const { return AnimationPoseAccess::Writes; }
        void                runAnimationPhase( AnimationPhase phase, SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& context );
        void                prepareAnimationFrame( SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& context );
        /** @brief 준비가 할 일(다시 읽힌 클립 받기)이 있으면 true 입니다(워커 — `AnimationPhaseTaskTable::_prepareNeeded`). */
        bool             isPrepareNeeded() const;
        AnimationPlayer* findSyncPlayer( hashed_string& outGroupName, float32& outWeight );
        void             captureAnimationResult( const SkeletalMeshComponent& skeletalMesh );
        void             finishAnimationFrame( SkeletalMeshComponent& skeletalMesh );
        /** @brief 마무리가 할 일(알림 보내기 · 루트 모션 적용)이 있으면 true 입니다(워커 — `AnimationPhaseTaskTable::_finishNeeded`). 받는 쪽도 루트 모션도 없는 애니메이터는 직렬 마무리 순회에서 빠진다. */
        bool                            isFinishNeeded( const SkeletalMeshComponent& skeletalMesh ) const;
        void                            onAnimationMeshDetached( SkeletalMeshComponent& skeletalMesh );
        shared_ptr<const AnimationClip> findSharedPoseClip( const AnimationClip* pClip ) const;
        void                            collectDebugState( AnimationDebugState& inoutState ) const;
        /** @brief 진단 상태에 층 하나를 더합니다. 재생할 것이 없는 플레이어(비어 있는 슬롯)는 더하지 않습니다. */
        void appendDebugLayer( const hashed_string& layerName, const hashed_string& maskName, float32 weight, const AnimationPlayer& player, AnimationDebugState& inoutState ) const;
        /** @brief 루트 모션 수정자 등록의 구독이 풀렸습니다. 그 수정자를 뺍니다(주소로만 찾는다). */
        void releaseRootMotionModifier( IRootMotionModifier* pModifier ) { VectorUtil::removeSingle( _listRootMotionModifier, pModifier ); }
        /** @brief 시퀀서 덮어쓰기 자리의 구독이 풀렸습니다. 그 자리만 뺍니다. */
        void closeSequencerOverride( uint64 overrideID );

        /**
         * @brief 화면에 보인 지난 두 포즈입니다. inertialization · 이어 섞기의 출발 포즈와 출발 속도가 여기서 나옵니다.
         * @details 출발 포즈는 "지금 화면에 보이는 포즈" 여야 한다. 화면 밖 · 숨김으로 포즈를 건너뛴 프레임이 끼면(`AnimationFrameContext::_bOnScreen` 거짓) 아무도 보지 않은
         *          옛 포즈라 무효로 표시한다(`invalidate`) — 다시 보일 때 옛 포즈에서 출발해 튀지 않는다. LOD 주기로 건너뛴 화면 안 프레임은 지난 포즈가 그대로
         *          보이므로 남기고, 속도는 두 포즈 사이의 실제 시간(`_recordDeltaSeconds`)으로 구한다(한 프레임 시간으로 나누면 주기 배만큼 빠르다).
         */
        struct PoseHistory
        {
            /** @brief 시간 단계마다 흐른 시간을 셉니다(배율 적용). */
            void advance( float32 deltaSeconds ) { _secondsSinceLast += deltaSeconds; }
            /** @brief 이번 프레임에 만든 포즈를 기록합니다. 지난 포즈는 한 칸 뒤로 밀립니다. */
            void record( const Pose& pose )
            {
                std::swap( _previous, _last );
                _last               = pose;
                _recordDeltaSeconds = _secondsSinceLast;
                _secondsSinceLast   = 0.0f;
                _bPreviousValid     = _bLastValid;
                _bLastValid         = SW_TRUE;
            }
            /** @brief 기록을 무효로 표시합니다(포즈가 화면에 보이지 않은 프레임이 끼었다). */
            void invalidate()
            {
                _bLastValid     = SW_FALSE;
                _bPreviousValid = SW_FALSE;
            }
            /** @brief 화면에 보인 지난 포즈에서 @p targetPose 로 이어 가는 inertialization 을 시작합니다. 기록이 무효면 @p inoutInertializer 를 비워 새 포즈에서 바로 시작합니다. */
            void beginInertialization( PoseInertializer& inoutInertializer, const Pose& targetPose, Duration halfLife ) const;
            /** @brief 출발 포즈입니다. 무효면 nullptr 입니다. */
            const Pose* findLast() const { return _bLastValid == SW_TRUE ? &_last : nullptr; }

        private:
            Pose    _last{};
            Pose    _previous{};
            float32 _recordDeltaSeconds{ 0.0f }; ///< 두 기록 사이의 시간(초). 출발 속도를 구할 때 쓴다
            float32 _secondsSinceLast{ 0.0f };
            uint8   _bLastValid{ SW_FALSE };
            uint8   _bPreviousValid{ SW_FALSE };
        };

        /**
         * @class PoseTransition
         * @brief 주 그래프의 전이가 화면에 보인 포즈에서 이어지게 합니다. 끊긴 페이드는 지난 포즈를 이어 섞고, inertialization 전이는 지난 포즈와의 차이를 줄여 갑니다.
         * @details 페이드가 다른 페이드로 끊기면 플레이어는 섞이던 한 칸을 버린다(최대 절반이 한 프레임에 사라져 튄다). 끊긴 순간의 포즈(지난 기본 포즈)를 새 페이드 길이 동안 지금 포즈
         *          위에서 사라지게 해 이어 붙인다 — 상태가 짧게 오가도 포즈는 이어진다. 포즈 버퍼에서 나오므로 되살릴 값에 싣지 않는다.
         */
        class PoseTransition
        {
        public:
            PoseTransition();

            /** @brief 시간 단계입니다. 플레이어의 끊김 · inertialization 횟수가 올랐으면 새로 시작합니다. @p bHistoryBroken 이면 기록한 포즈는 아무도 보지 않은 옛 포즈입니다. */
            void advance( const AnimationPlayer& player, float32 deltaSeconds, bool bHistoryBroken );
            /** @brief 방금 샘플한 기본 포즈(레이어 전) @p inoutPose 를 지난 포즈에서 이어 주고 화면에 보인 포즈로 기록합니다. */
            void apply( const AnimationPlayer& player, Pose& inoutPose );
            /** @brief 지난 포즈를 버립니다. @p player 의 지금 횟수는 본 것으로 맞춰 끊김으로 읽지 않습니다. */
            void reset( const AnimationPlayer& player );
            /** @brief 이어 주는 중이면 true 입니다. 남은 차이가 유닛마다 달라 군중 묶음과 포즈를 나누지 못한다. */
            bool isActive() const { return _inertializer.isActive() || _bInertializationPending == SW_TRUE || _bCarryingOver == SW_TRUE; }

        private:
            PoseHistory            _history;
            Pose                   _carryOverPose; ///< 끊긴 순간의 포즈다. 새 페이드 길이 동안 현재 포즈로 섞이며 사라진다
            PoseInertializer       _inertializer;  ///< inertialization 전이의 남은 차이다(기본 포즈에 더한다)
            Duration               _carryOverDuration;
            float32                _carryOverElapsed;
            uint32                 _seenInterruptCount;       ///< 플레이어의 중단 횟수를 마지막으로 확인한 값
            uint32                 _seenInertializationCount; ///< 플레이어의 inertialization 횟수를 마지막으로 확인한 값
            uint8                  _bCarryingOver           : 1;
            uint8                  _bInertializationPending : 1; ///< 새 inertialization 이 다음 포즈 계산에서 시작되기를 기다린다
            [[maybe_unused]] uint8 _reserved                : 6;
        };

        class PoseNodeSampler;

        class PoseNodeRootMotionSource;

        template <typename TClipVisit>
        class PlayableClipSink;

        /** @brief 레이어 하나의 실행 상태입니다. */
        struct LayerState
        {
            AnimationLayerDef             _desc;
            SharedAssetRef<AnimationClip> _clip;
            GraphInstance*                _pLinkedGraph{ nullptr }; ///< 슬롯 레이어를 채운 그래프다(`_listLinkedGraph` 안). 클립 레이어와 비어 있는 슬롯은 nullptr 이다
            AnimationPlayer               _player;
            vector<float32>               _listBoneWeight;              ///< 본 마스크(본 수 크기)다. 스켈레톤이 바뀌면 다시 만든다
            IdentityToken                 _maskSkeletonID;              ///< 본 마스크를 지은 스켈레톤의 내용 토큰(`Skeleton::getContentID`). 비면 다음 평가가 다시 짓는다
            const AnimationGraphLayerDef* _pGraphLayer{ nullptr };      ///< 그래프 레이어면 그 데이터다(주 그래프 안). 코드 레이어면 nullptr 이다
            const AnimationBoneMaskDef*   _pBoneMask{ nullptr };        ///< 그래프 레이어의 본 마스크다(주 그래프 안). nullptr 이면 `_desc._maskRootBone` 을 쓴다
            Pose                          _additiveReference;           ///< 가산 기준(클립 시각 0, 본 포즈)
            PoseInertializer              _inertializer;                ///< 다시 시작할 때 끊긴 레이어 포즈에서 이어 간다(`_desc._halfLife` 가 0 보다 클 때)
            PoseHistory                   _history;                     ///< 화면에 얹힌 지난 레이어 포즈다(inertialization 의 출발 · 속도)
            AnimationLODFade              _lodFade;                     ///< 그래프 레이어의 LOD 가중치다(`max_lod`). 코드 레이어는 1 그대로다
            uint8                         _bRestartPending{ SW_FALSE }; ///< 다음 평가에서 inertialization 을 시작한다

            /** @brief 이번 프레임에 얹는 가중치입니다(레이어 가중치 × LOD 가중치). */
            float32 computeAppliedWeight() const { return _desc._weight * _lodFade._weight; }
            /** @brief 본 이름으로 거르는 레이어인지입니다(데이터 마스크 또는 마스크 뿌리 본). */
            bool isMasked() const { return _pBoneMask != nullptr || _desc._maskRootBone.empty() == false; }
        };

        /** @brief 같은 오브젝트의 유닛에 붙습니다. */
        void linkToUnit();
        /** @brief 그래프를 다시 읽고 노드의 클립을 미리 읽습니다(그 자리에서). 그래프 레이어와 블렌드 스페이스 상태도 다시 만듭니다. 시작 때 요청해 둔 로드는 버립니다. */
        void loadGraph();
        /** @brief 시작 때의 그래프 읽기입니다. 클립은 비동기로 요청하고(`requestClipLoads`), 다 읽혔으면 그 자리에서 마무리합니다. */
        void loadGraphForBeginPlay();
        /** @brief 두 그래프 읽기(`loadGraph` · `loadGraphForBeginPlay`)의 머리입니다. 애니메이션 셋 · 그래프 파일 · 연결 레이어 그래프를 다시 읽고 파라미터를 선언합니다. */
        void loadGraphAssets();
        /** @brief 그래프가 이름 붙인 클립(노드 · 블렌드 표본 · 레이어, 연결 레이어의 그래프까지)과 그래프 밖 시작 상태의 클립을 비동기로 요청합니다(이미 표에 있는 것은 빼고). */
        void requestClipLoads();
        /** @brief @p graph 의 노드와 블렌드 표본이 이름 붙인 클립을 비동기로 요청합니다. */
        void requestNodeClipLoads( const AnimationGraphAsset& graph );
        /** @brief `_listLinkedLayer` 의 그래프 파일을 다시 읽습니다. 레이어가 빌린 것을 먼저 놓습니다. 포즈는 `rebuildLinkedGraphs` 뒤에 나옵니다. */
        void loadLinkedGraphs();
        /** @brief 주 그래프와 연결 레이어 그래프의 파라미터 선언으로 `_parameters` 의 키를 정합니다(되살린 값은 남는다). */
        void declareParameters();
        /** @brief 클립 하나를 비동기로 요청합니다. 이름이 비었거나 이미 표에 있거나 요청한 클립이면 아무것도 하지 않습니다. */
        void requestClipLoad( const hashed_string& clipName );
        /** @brief 요청한 클립이 다 읽혔으면 표에 넣고 그래프를 지은 뒤 미뤄 둔 재생을 합니다. 아직 읽는 중이면 false 입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool finishClipLoadsIfComplete();
        /**
         * @brief 클립이 다시 읽혔으면 클립을 빌린 것(레이어 · 그래프 플레이어 · 블렌드 스페이스의 날 포인터, 트랙 → 본 표)을 새 판으로 다시 짓습니다(게임 스레드, 단계 앞).
         * @details 셋을 같은 경로로 다시 거는 길(`setAnimationSetPath`)이라 상태와 위상을 잇는다. 옛 판은 다시 읽은 뒤 한 프레임 넘게 살아 있어(`AssetLoadTable::followRefs`) 그 사이 날 포인터가 끊기지 않는다.
         */
        void refreshReloadedClips();
        /** @brief 시작 상태를 재생합니다. */
        void startInitialState();
        /** @brief 그래프가 선 뒤의 첫 재생입니다. 되살린 인스턴스는 읽은 값으로 되돌리고(`restorePlayback`), 아니면 `_bPlayOnBegin` 일 때 시작 상태를 튼다. */
        void startBeginPlayback();
        /** @brief 되살릴 슬롯의 클립이 그래프 · 셋 어디에도 올 곳이 없어 `setClip` 을 기다려야 하면 true 입니다. */
        bool isAwaitingRuntimeClip() const;
        /** @brief 살아 있는 플레이어 · 레이어를 되살릴 값(`_playback` · `_listGraphLayerPlayback` · `_listCodeLayerPlayback`)에 비춥니다. */
        void capturePlayback();
        /** @brief @p listLayer 를 @p outListPlayback 에 비춥니다(같은 차례). */
        void captureLayerPlayback( const vector<LayerState>& listLayer, vector<AnimationLayerPlayback>& outListPlayback ) const;
        /**
         * @brief 되살릴 값으로 플레이어 · 그래프 레이어 · 코드 레이어를 되돌립니다(그래프가 선 뒤, 게임 스레드). 포즈 버퍼(이어 섞기 · inertialization)는 싣지 않으므로 비운다.
         * @return 이름을 못 찾았거나 그래프 레이어 수가 다르면 오류를 남기고 false 입니다. 시작 상태로 물러서지 않는다 — 기록과 다른 포즈로 이어 가지 않는다.
         */
        bool restorePlayback();
        /** @brief 클립을 기다리는 동안 미룬 재생(코드의 `play`, 없으면 시작 상태)을 합니다. */
        void runDeferredPlayback();
        /**
         * @brief 주 그래프 · 연결 레이어 그래프의 재생할 것과 그래프 레이어를 다시 만들고 상태 기계를 세웁니다. 이 애니메이터가 재생할 수 없는 것을 그래프가 적었으면 파일을 못 읽은 것과 같이
         *        그래프를 쓰지 않습니다 — 빠진 노드 · 레이어만 빼고 도는 그래프는 데이터가 말한 것과 다른 포즈를 낸다.
         */
        void applyGraphPlayables();
        /**
         * @brief 표의 클립이 다른 클립으로 바뀌었으면 그래프의 재생할 것을 다시 짓습니다(재생은 멈춘다). 부르는 쪽은 이 호출이 끝날 때까지 @p pOldClip 을 살려 둡니다.
         * @details 상태 기계 · 블렌드 스페이스 표본 · 포즈 노드 입력 · 연결 레이어 그래프가 모두 클립을 포인터로 빌린다 — 주 상태 기계만 멈추면 나머지가 풀린 클립을 읽는다.
         */
        void rebuildForReplacedClip( const AnimationClip* pOldClip, const AnimationClip* pNewClip );
        /**
         * @brief 연결 레이어 그래프의 재생할 것을 다시 만들고 상태 기계에 겁니다.
         * @return 그래프를 읽지 못했거나, 그래프가 또 레이어를 적었거나(한 단계만 지원), 주 그래프에 없는 슬롯을 채우면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool rebuildLinkedGraphs();
        /** @brief 그래프 레이어와 모든 그래프의 상태 기계 · 재생할 것을 놓습니다(빌린 쪽부터). */
        void releaseGraphPlayables();
        /** @brief 슬롯을 채운 그래프입니다. 비어 있는 슬롯이면 nullptr 입니다. */
        GraphInstance* findLinkedGraph( const hashed_string& slot ) const;
        /** @brief `_listLinkedLayer` 가 바뀌었습니다. 그래프를 다시 읽고 레이어를 다시 만듭니다. 주 상태 기계는 그대로 돕니다. */
        void refreshLinkedLayers();
        /** @brief @p player 의 지금 칸을 @p inoutPose 에 샘플하고, 페이드 중이면 다음 칸을 @p scratchPose 에 샘플해 섞습니다(주 그래프 · 연결 레이어 그래프가 같이 쓴다). */
        void samplePlayerIntoPose( const AnimationPlayer& player, const Skeleton& skeleton, Pose& inoutPose, Pose& scratchPose, const uint8* pBoneMask );
        /** @brief @p player 의 재생 중인 항목(현재 · 다음 슬롯과 블렌드 스페이스의 알림 표본)을 덧붙입니다. */
        void appendPlayerPlayables( const AnimationPlayer& player, vector<const IAnimationPlayable*>& inoutListPlayable ) const;
        /** @brief 그래프의 "layers" 로 그래프 레이어를 다시 만듭니다. 클립을 못 찾은 레이어가 있으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool rebuildGraphLayers();
        /** @brief 코드 레이어의 클립을 지금 셋에서 다시 찾습니다. 위상은 잇고, 없는 이름은 오류를 남기고 그 레이어를 끕니다. */
        void rebindCodeLayers();
        /** @brief 재생할 것이 이 애니메이터의 블렌드 스페이스 상태면 그것을, 아니면(클립) nullptr 을 반환합니다. */
        const BlendSpaceState* findBlendSpaceState( const IAnimationPlayable* pPlayable ) const;
        /**
         * @brief 재생할 것(클립, 블렌드 스페이스 상태, 포즈 노드)을 @p time 에 샘플해 @p inoutPose 에 씁니다.
         * @details 포즈 노드는 여기서 평가한다(`IAnimationPoseNode::evaluatePose`) — 언리얼 AnimGraph 는 Update(시간 · 상태)와 Evaluate(포즈)를 나누는데, 여기서 시간은 상태 기계의
         *          커서(시간 단계)가 들고 노드는 그 시각을 포즈로 바꾸기만 한다. 몽타주의 섹션 위치는 커서 시각에서 길을 따라 걸어 구하므로 포즈를 건너뛴 프레임(LOD)도 따라잡는다.
         */
        void samplePlayableIntoPose( const IAnimationPlayable& playable, float32 time, const Skeleton& skeleton, Pose& inoutPose, const uint8* pBoneMask );
        /** @brief 재생할 것이 @p step 동안 낸 루트 모션입니다. 블렌드 스페이스면 표본의 움직임을 가중치로 섞습니다. */
        BoneTransform computePlayableRootMotion( const IAnimationPlayable& playable, const AnimationTimeStep& step ) const;
        /** @brief 재생할 것의 커브를 @p weight 를 곱해 이번 프레임 커브 값에 더합니다. */
        void accumulatePlayableCurves( const IAnimationPlayable& playable, float32 time, float32 weight );
        /** @brief 클립 하나의 커브를 @p weight 를 곱해 이번 프레임 커브 값에 더합니다. */
        void accumulateClipCurves( const AnimationClip& clip, float32 time, float32 weight );
        /** @brief 레이어 하나를 @p inoutPose(@p skeletalMesh 의 로컬 포즈)에 얹습니다. 본 마스크가 있는 레이어는 유닛이 데이터 스켈레톤을 받기 전에는 얹지 않습니다. */
        void applyLayer( LayerState& layer, const SkeletalMeshComponent& skeletalMesh, Pose& inoutPose, const uint8* pBoneMask );
        /** @brief 마스크의 맨 위 뼈(부모가 마스크 밖)의 레이어 로컬 회전을, 레이어의 메시 공간 방향이 기준 포즈의 부모 아래에서 그대로 나오게 바꿉니다(`AnimationLayerBlend::OverrideMeshSpace`). */
        void alignMaskRootsInMeshSpace( const Skeleton& skeleton, const Pose& basePose, const float32* pBoneWeight, Pose& inoutLayerPose );
        /**
         * @brief 클립을 @p time 에 샘플해 @p inoutPose(레퍼런스로 시작한 본 포즈)에 씁니다.
         * @param pBoneMask 본 LOD 마스크(본 수 크기이며 0 이면 평가하지 않고 레퍼런스로 둔다). nullptr 이면 모든 본입니다.
         */
        void sampleClipIntoPose( const AnimationClip& clip, float32 time, const Skeleton& skeleton, Pose& inoutPose, const uint8* pBoneMask = nullptr );
        /** @brief 레이어의 본 마스크를 스켈레톤에 맞춥니다. */
        void refreshLayerMask( LayerState& layer, const Skeleton& skeleton );
        /** @brief 시간 단계입니다. */
        void advanceTime( const AnimationFrameContext& context );
        /**
         * @brief 유닛의 LOD 등급으로 그래프 레이어와 블렌드 스페이스 상태(주 그래프 · 연결 레이어 그래프)의 LOD 가중치를 @p deltaSeconds(벽시계, 재생 속도 전)만큼 옮깁니다.
         * @details 유닛이 없으면 기본 판정(등급 0 — 모두 켜짐)입니다. 시간 단계는 포즈를 건너뛰는 프레임에도 돌아 페이드가 끊기지 않는다.
         */
        void updateLODFades( float32 deltaSeconds );
        /** @brief 기본 포즈 단계입니다. */
        void populateBasePose( SkeletalMeshComponent& skeletalMesh );
        /** @brief 이번 프레임의 알림을 받는 쪽에 넘깁니다(게임 스레드). */
        void dispatchNotifies();
        /** @brief 루트 모션을 오브젝트에 옮깁니다(게임 스레드). */
        void applyRootMotion( SkeletalMeshComponent& skeletalMesh );
        /** @brief 코드가 더한 레이어를 모두 제거합니다(그래프의 레이어는 그래프 데이터라 남습니다). */
        void clearLayers();
        /** @brief 지금 재생 중인 항목(현재와 다음 슬롯, 레이어)을 @p outListPlayable 에 채웁니다(비우고 채웁니다). */
        void collectActivePlayables( vector<const IAnimationPlayable*>& outListPlayable ) const;
        /**
         * @brief 이번 프레임 포즈를 군중 묶음과 나눌 수 있으면 요청을 채웁니다. 반복 클립 하나를 블렌드, 레이어, 시퀀서 덮어쓰기 없이 재생 중일 때입니다.
         * @details 시간, 상태 기계, 알림, 루트 모션, 커브는 나눠도 이 애니메이터가 계속 처리한다(시간 단계). 나누는 것은 포즈뿐이다.
         */
        bool describeSharedPose( AnimationSharedPoseRequest& outRequest ) const;

    private:
        PROPERTY( Category = "Animation", DisplayName = "Animation Graph", Tooltip = "State machine graph; nodes name clips" )
        AssetRef<AnimationGraphAsset> _animationGraphPath;
        PROPERTY( Category = "Animation", DisplayName = "Animation Set", Tooltip = "Name to clip table (*.animset.xml); the import writes one beside each model" )
        AssetRef<AnimationSet> _animationSetPath;
        PROPERTY( Category = "Animation", DisplayName = "Linked Layers", Tooltip = "Graphs that fill the layer slots of the animation graph; an unfilled slot adds nothing" )
        vector<AnimationLinkedLayerBinding> _listLinkedLayer{};
        PROPERTY( Category = "Animation", DisplayName = "Initial State", Tooltip = "State (or clip) played at begin play; empty uses the graph entry node" )
        string _initialState{};
        /**
         * @brief 주 그래프 플레이어의 되살릴 값입니다. 프레임의 포즈 단계 뒤 · 재생 호출 · 레이어 호출마다 `capturePlayback` 이 비춘다.
         * @details 살아 있는 플레이어는 재생할 것을 포인터로 쥐는데, 그 포인터는 클립을 다 읽고 그래프를 지어야 생긴다. 상태 읽기는 시작 전에 오므로 이름으로 비춘 값을 싣고,
         *          되살린 인스턴스는 그래프가 선 뒤 `restorePlayback` 이 이 값으로 플레이어를 되돌린다(리플레이 키 · 세이브 · 핫 리로드 · 상태 바이트가 같은 길).
         */
        PROPERTY( RuntimeState )
        AnimationGraphPlayerState _playback;
        PROPERTY( RuntimeState )
        vector<AnimationLayerPlayback> _listGraphLayerPlayback; ///< 그래프 레이어(`_listGraphLayer`)의 되살릴 값 — 같은 차례
        PROPERTY( RuntimeState )
        vector<AnimationLayerPlayback> _listCodeLayerPlayback; ///< 코드 레이어(`_listLayer`)의 되살릴 값 — 같은 차례라 레이어 번호를 쥔 쪽(래그돌 움찔)이 그대로 잇는다
        PROPERTY( Category = "Playback", DisplayName = "Blend Seconds", Tooltip = "Default crossfade length for transitions", Min = 0.0, Max = 5.0, Units = s )
        Duration _blend{ Duration::fromMilliseconds( 200 ) };
        PROPERTY( Category = "Playback", DisplayName = "Play Rate", Tooltip = "Playback speed multiplier", Min = 0.0, Max = 10.0 )
        float32 _playRate{ 1.0f };
        PROPERTY( Category = "Sync", DisplayName = "Sync Group", Tooltip = "Units in the same sync group follow the heaviest one's phase" )
        hashed_string _syncGroup{};
        PROPERTY( Category = "Sync", DisplayName = "Sync Weight", Tooltip = "Leader is the member with the largest weight", Min = 0.0 )
        float32 _syncWeight{ 1.0f };

        PROPERTY( NoSave )
        AnimationClipTable _clipTable;
        PROPERTY( NoSave )
        GraphInstance _mainGraph; ///< `_animationGraphPath` 의 그래프다(`_clipTable` 을 빌린다)
        PROPERTY( RuntimeState )
        AnimationParameterSet _parameters{}; ///< 게임 코드가 쓰는 파라미터 그 자체다(트리거 포함) — 비추지 않고 바로 싣는다
        PROPERTY( CustomSave )
        DeferredStateRestore _restore; ///< 시작 전에 받은 상태
        PROPERTY( NoSave )
        PendingClipLoads _clipLoads; ///< 시작 때 요청해 아직 표에 넣지 않은 클립과 그동안 미룬 재생(`requestClipLoads`)
        PROPERTY( NoSave )
        AssetReloadWatch<AnimationClip> _clipReload; ///< 클립을 빌린 것을 지은 때의 클립 캐시 다시 읽기 횟수(`refreshReloadedClips`)
        PROPERTY( NoSave )
        vector<LayerState> _listLayer;
        PROPERTY( NoSave )
        vector<LayerState>    _listGraphLayer;    ///< 그래프 "layers" 의 레이어다. 코드 레이어보다 먼저 얹는다
        const vector<uint32>* _pListMirroredBone; ///< 이번 기본 포즈 단계의 짝 본 번호 표(`SkeletalMeshComponent::getOrCreateMirroredBones`, 없으면 nullptr)
        PROPERTY( NoSave )
        vector<unique_ptr<GraphInstance>> _listLinkedGraph; ///< `_listLinkedLayer` 의 그래프를 읽은 것이다
        PROPERTY( NoSave )
        vector<Pose> _listScratchSamplePose;
        PROPERTY( NoSave )
        vector<const Pose*> _listScratchSamplePosePointer;
        PROPERTY( NoSave )
        vector<float32> _listScratchSampleWeight;
        PROPERTY( NoSave )
        AnimationNotifyDispatch _notifyDispatch; ///< 받는 쪽과 이번 프레임에 울린 알림(다음 평가까지 유효)
        PROPERTY( NoSave )
        vector<const IAnimationPlayable*> _listActivePlayable; ///< 받는 쪽에 넘길 재생 중인 항목이다(재사용)
        PROPERTY( NoSave )
        vector<IRootMotionModifier*>              _listRootMotionModifier;
        Subscription::Target<IRootMotionModifier> _rootMotionModifierSubscriptionTarget; ///< `_listRootMotionModifier` 의 등록 구독을 내준다(풀리면 `releaseRootMotionModifier`). 리플렉션 클래스라 기반을 더하지 않고 멤버로 둔다
        PROPERTY( NoSave )
        CurveAccumulator _curves; ///< 이번 프레임 커브(이름 → 값)
        PROPERTY( NoSave )
        Pose _scratchPose;
        PROPERTY( NoSave )
        Pose _scratchTrackPose;
        PROPERTY( NoSave )
        Pose _scratchLayerPose;
        PROPERTY( NoSave )
        vector<float4x4> _listBaseModelScratch; ///< 메시 공간 덮기의 기준 포즈 모델 공간(프레임마다 다시 쓴다)
        PROPERTY( NoSave )
        vector<float4x4> _listLayerModelScratch; ///< 메시 공간 덮기의 레이어 포즈 모델 공간
        PROPERTY( NoSave )
        Pose _scratchLinkedPose;
        PROPERTY( NoSave )
        vector<uint8> _listScratchTrackMask; ///< 본 LOD 마스크를 트랙 순서로 옮긴 것(샘플마다 재사용)
        PROPERTY( NoSave )
        PoseTransition _poseTransition; ///< 기본 포즈(레이어 전)를 지난 포즈에서 이어 준다
        PROPERTY( NoSave )
        SequencerOverrideStack _sequencerOverrides; ///< 시퀀서가 연 덮어쓰기 자리(`openSequencerOverride`)
        PROPERTY( NoSave )
        BoneTransform          _rootMotionDelta;
        AnimationPhaseTaskLink _phaseTaskLink; ///< 같은 오브젝트의 유닛에 건 단계 작업
        PROPERTY( NoSave )
        float32 _lastDeltaSeconds; ///< 마지막 시간 단계의 델타 시간(배율 적용)
        PROPERTY( NoSave )
        float32 _initialTime; ///< 시작 상태의 첫 시각(초, 저장하지 않는 런타임 값)
        PROPERTY( NoSave )
        uint64 _lastTimeFrameIndex; ///< 마지막 시간 단계의 프레임 번호다. 사이가 비면(쉬었다) 지난 포즈가 낡았다
        PROPERTY( Category = "Animation", DisplayName = "Extract Root Motion", Tooltip = "Move the object by the clip's root motion track" )
        uint8 _bExtractRootMotion : 1;
        PROPERTY( Category = "Animation", DisplayName = "Play On Begin", Tooltip = "Start the initial state at begin play" )
        uint8 _bPlayOnBegin : 1;
        PROPERTY( Category = "Animation", DisplayName = "Root Motion Through Controller",
                  Tooltip = "Move by root motion through the sibling character controller (collides, climbs steps) instead of writing the transform" )
        uint8 _bRootMotionThroughController : 1;
        PROPERTY( NoSave )
        uint8 _bPoseShownThisFrame : 1; ///< 이번 프레임에 포즈를 만들었거나 지난 포즈가 화면에 그대로 보인다(다음 시간 단계가 기록의 유효를 판정한다)
        PROPERTY( NoSave )
        uint8                  _bPlaybackRestorePending : 1; ///< 읽은 되살릴 값(`_playback`)으로 그래프가 선 뒤 플레이어를 되돌린다(`restorePlayback`)
        [[maybe_unused]] uint8 _reserved                : 3;
    };
} // namespace sw
