/**
 * @file SpriteAnimatorComponent.h
 * @brief 2D 스프라이트 애니메이터 컴포넌트입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/Animation/Graph/AnimationGraphAsset.h"
#include "Engine/Animation/Graph/AnimationGraphPlayer.h"
#include "Engine/Animation/IAnimationNotifyListener.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Asset/AssetRef.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Visual/2D/Sprite/SpriteClipPlayable.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AnimationGraphAsset;
    class SpriteAnimatorComponent;
    class SpriteClipAsset;
    class SpriteComponent;

    /**
     * @class SpriteAnimatorClipSource
     * @brief 상태 기계(`AnimationGraphPlayer`)가 상태 이름을 재생 항목으로 해석할 때 애니메이터의 구간(`SpriteClipPlayable`)을 그 이름으로 맞춰 줍니다.
     * @details 리플렉션 컴포넌트는 기반 클래스 하나만 두므로 인터페이스는 이 작은 객체가 구현한다(스켈레탈 애니메이터의 `SkeletalAnimatorClipSource` 와 같은 방식이다).
     */
    class SW_API SpriteAnimatorClipSource final : public IAnimationPlayableSource
    {
    public:
        explicit SpriteAnimatorClipSource( SpriteAnimatorComponent& owner );
        const IAnimationPlayable* findPlayable( const hashed_string& name ) const override;

    private:
        SpriteAnimatorComponent& _owner;
    };
} // namespace sw

namespace sw
{
    /**
     * @class SpriteAnimatorLODClient
     * @brief 스프라이트 애니메이터가 애니메이션 LOD 판정에 노출하는 인터페이스 구현입니다(`SkeletalMeshLODClient` 와 같은 방식).
     */
    class SW_API SpriteAnimatorLODClient final : public IAnimationLODClient
    {
    public:
        explicit SpriteAnimatorLODClient( SpriteAnimatorComponent& owner );

        [[nodiscard]] bool findAnimationLODBounds( float3& outCenter, float32& outRadius ) const override;
        bool               isRendered() const override;
        void               applyAnimationLOD( const AnimationLODState& state ) override;

    private:
        SpriteAnimatorComponent& _owner;
    };

    /**
     * @class SpriteAnimatorRewindClient
     * @brief 스프라이트 애니메이터가 되감기 기록(개발 도구)에 노출하는 인터페이스 구현입니다. 상속이 하나라 LOD 쪽과 별도 객체다.
     */
    class SW_API SpriteAnimatorRewindClient final : public IAnimationRewindClient
    {
    public:
        explicit SpriteAnimatorRewindClient( SpriteAnimatorComponent& owner );

        const Component* findRewindTarget() const override;
        void             collectDebugState( AnimationDebugState& inoutState ) const override;
        void             applyRewindState( const AnimationDebugState& state ) override;

    private:
        SpriteAnimatorComponent& _owner;
    };
} // namespace sw

namespace sw
{
    /**
     * @class SpriteAnimatorComponent
     * @brief 같은 오브젝트의 `SpriteComponent` 가 가진 클립(`.sprite.xml`)의 프레임을 시간에 맞춰 넘깁니다.
     * @details 애니메이션 이름은 클립의 이름 붙은 구간(`SpriteClipAsset::findFrameRange`)을 고르고, 프레임 수와 프레임별 시간도 클립에서 가져온다.
     *          프레임에 시간이 없으면(0) `_frameRate` 로 넘긴다. 그래프(`_animationGraphPath`)는 애니메이션 이름과 "끝나면 다음"을 정한다.
     *          넘긴 프레임은 스프라이트의 프레임 번호(`SpriteComponent::setClipFrame`)로 간다.
     *
     *          트랜스폼 키(`SpriteClipAsset::_listKey`). 클립에 키가 있으면 재생 중 스프라이트의 로컬 위치 x, y 와 Z 축 회전을 키 값으로 정한다
     *          (z 위치, 다른 축 회전, 스케일은 그대로). 키 시간은 클립 타임라인의 초이고, 현재 구간의 프레임 시작 시간에 그 프레임 안에서 흐른
     *          시간을 더한 값에서 읽는다(`SpriteClipAsset::sampleTransformKey`). 키가 없는 클립은 트랜스폼에 손대지 않는다.
     *          오브젝트의 루트(primary 씬 컴포넌트)는 움직이지 않는다. 스프라이트가 루트면 키를 적용하지 않고 재생마다 한 번 알린다.
     *          루트를 덮어쓰면 게임 코드와 물리가 옮긴 오브젝트 위치가 매 틱 키 값으로 되돌아간다. 키로 움직일 스프라이트는 루트 아래에 둔다
     *          (언리얼은 루트 모션을 켜지 않으면 애니메이션이 액터 루트를 옮기지 않고, 유니티 2D 도 움직이는 스프라이트를 자식에 둔다).
     */
    REFLECT( Category = "Animation 2D", DisplayName = "Sprite Animator Component", Tooltip = "2D Sprite frame animation controller", Meta = "Icon=Animation" )
    class SW_API SpriteAnimatorComponent : public Component
    {
        friend class SpriteAnimatorClipSource;
        friend class SpriteAnimatorLODClient;
        friend class SpriteAnimatorRewindClient;

    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup        = TickGroup::PostPhysics;
        static constexpr float32   kDefaultFrameRate = 12.0f;
        SpriteAnimatorComponent();
        ~SpriteAnimatorComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        /**
         * @brief 시간, 상태 기계, "끝나면 다음"은 매 틱 진행합니다. 스프라이트 프레임과 트랜스폼 키는 애니메이션 LOD 를 따릅니다. 어느 뷰에도
         *        안 보이면 넘기지 않고, 주기가 1 보다 크면 그 주기의 프레임에만 넘깁니다(다시 보이게 되면 그 프레임에 곧바로 맞춥니다).
         *        되감는 동안에는 진행하지 않습니다(기록된 프레임이 적용됩니다).
         */
        void onTick( TickContext& context ) override;
        /**
         * @brief 그래프 경로(`_animationGraphPath`)가 바뀌면(인스펙터, 에셋 핫 리로드 알림. 값이 같아도) 그래프를 다시 읽습니다.
         * @details 재생 중이면 현재 애니메이션이 새 그래프에도 있을 때 그대로 이어 가고, 없으면 시작 애니메이션(`findStartAnimation`)을 처음부터 재생한다.
         */
        void onPropertyChanged( hashed_string propertyName ) override;

        /** @brief 이름이 일치하는 구간을 처음부터 재생합니다. 반복 여부는 클립의 구간이 정합니다(구간 이름이 없는 클립은 반복합니다). */
        void play( const string& animationName );
        /** @brief 이름이 일치하는 구간을 처음부터 재생합니다. 반복 여부를 직접 정합니다(그래프의 "끝나면 다음"은 반복하지 않습니다). */
        void play( const string& animationName, LoopMode loopMode );
        FUNCTION( Category = "Playback", DisplayName = "Stop", CallInEditor )
        void stop();
        FUNCTION( Category = "Playback", DisplayName = "Pause", CallInEditor )
        void pause();
        FUNCTION( Category = "Playback", DisplayName = "Resume", CallInEditor )
        void resume();
        /** @brief 구간 안의 프레임으로 이동합니다(0 미만은 0, 구간보다 크면 마지막). */
        void setFrame( int32 frame );

        string        getCurrentAnimation() const;
        void          setCurrentAnimation( const string& animation );
        const string& getAnimationGraphPath() const { return _animationGraphPath.path(); }

        LoopMode getLoopMode() const;
        /** @brief 지금 재생의 반복 방식을 바꿉니다. `PingPong` 은 오류를 남기고 false 입니다. */
        bool setLoopMode( LoopMode loopMode );

        /** @brief 시간이 없는 프레임(0 ms)을 넘기는 속도입니다(초당 프레임). 클립 프레임에 시간이 있으면 그 값이 우선합니다. */
        float32 getFrameRate() const;
        void    setFrameRate( float32 rate );

        /** @brief 현재 구간의 프레임 수입니다. 클립에서 가져오며 직접 정하지 않습니다. 클립이 없으면 1 입니다. */
        int32 getTotalFrames() const;
        /** @brief 현재 구간이 클립의 몇 번째 프레임에서 시작하는지 나타냅니다. */
        int32 getFirstClipFrame() const { return _firstClipFrame; }

        /** @brief 구간 안의 현재 프레임입니다(0 .. getTotalFrames() - 1). 스프라이트가 보이는 클립 프레임은 `getFirstClipFrame() + getCurrentFrame()` 입니다. */
        int32 getCurrentFrame() const;
        bool  isPlaying() const;
        bool  isPaused() const;
        /**
         * @brief 알림을 받는 쪽을 등록합니다(소유하지 않으며, nullptr 이면 해제합니다). 틱(워커)마다 지나간 구간 알림을 넘깁니다(`AnimationNotifyFrame::_bFromTick`).
         * @details 스프라이트는 재생 항목 하나를 구간마다 다시 쓰므로, 구간이 바뀐 틱에는 `_bRestarted` 를 켠다(받는 쪽이 이전 구간의 열린 알림을 닫는다).
         */
        void                      setNotifyListener( IAnimationNotifyListener* pListener ) { _notifyDispatch.setListener( pListener ); }
        IAnimationNotifyListener* getNotifyListener() const { return _notifyDispatch.getListener(); }

    protected:
        /** @brief 애니메이션 시스템에 LOD 클라이언트로 등록합니다. */
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        void tryLoadAnimationGraph();
        /** @brief 시작 애니메이션입니다. 그래프가 있으면 그 진입 노드(`_startAnimation` 을 함께 적으면 오류), 없으면 `_startAnimation`(비었거나 `_listAnimation` 에 없으면 오류)입니다. 오류면 빈 문자열입니다. */
        string findStartAnimation() const;
        /** @brief 상태 기계가 다른 상태로 넘어갔으면(끝나면 다음) 이름, 반복, 구간을 따라 맞춥니다. */
        void syncStateFromPlayer();
        /** @brief 같은 오브젝트의 스프라이트입니다. 없으면 nullptr 입니다. */
        SpriteComponent* findSprite() const;
        /** @brief 같은 오브젝트 스프라이트의 클립입니다. 없으면 nullptr 입니다. */
        const SpriteClipAsset* findClip() const;
        /**
         * @brief 이름이 일치하는 구간(시작, 개수, 반복)을 클립에서 찾아 `_playable` 에 맞춥니다. 이름이 클립에 없으면 한 번 알리고 프레임 0 하나로 둡니다.
         * @return 클립이 정한 반복 여부입니다(구간 이름이 없는 클립은 반복).
         */
        LoopMode configurePlayable( const string& animationName );
        /** @brief 클립이 없을 때와 시간이 없는 프레임이 머무는 시간(1 / `_frameRate`)입니다. */
        float32 getFallbackFrameSeconds() const;
        /** @brief 스프라이트에 현재 프레임(구간 시작 + 현재 프레임)을 넘깁니다. */
        void updateSpriteFrame();
        /** @brief 클립 타임라인의 현재 시간(초)입니다. 구간 시작 시간에 재생 시간을 더한 값이며 구간 길이를 넘지 않습니다. */
        float32 computeClipTime() const;
        /** @brief 클립의 트랜스폼 키를 현재 시간에서 읽어 스프라이트의 로컬 위치 x, y 와 Z 회전에 씁니다. 키가 없거나 스프라이트가 루트이면 쓰지 않습니다. */
        void applyTransformKeys();

    private:
        PROPERTY( Category = "Animation", DisplayName = "Animation Graph", Tooltip = "Animation graph asset used by this animator" )
        AssetRef<AnimationGraphAsset> _animationGraphPath;
        PROPERTY( Transient )
        AnimationGraphAsset _graph;
        PROPERTY( Category = "Animation", DisplayName = "Current Animation", Tooltip = "Currently playing animation name" )
        string _currentAnimation{};
        PROPERTY( Category = "Animation", DisplayName = "Animation List", Tooltip = "Available animation names" )
        vector<string> _listAnimation{};
        /**
         * @brief 그래프 없이 플레이 시작에 트는 애니메이션입니다. 그래프가 없으면 필수이고, 그래프가 있으면 비워 둔다(시작은 그래프의 `entry` — 유니티 Animator Default State 자리).
         * @details 둘 다 적거나 둘 다 없으면 오류로 아무것도 틀지 않는다. 시작이 어디서 오는지 XML 만 보고 알 수 있게 한다. 목록의 첫 이름도 시작으로 삼지 않는다.
         */
        PROPERTY( Category = "Animation", DisplayName = "Start Animation", Tooltip = "Animation played at begin play without an animation graph (required then); leave empty with a graph, which starts at its entry node" )
        string _startAnimation{};
        PROPERTY( Transient )
        SpriteAnimatorClipSource _clipSource; ///< 상태 이름을 `_playable` 로 해석한다
        PROPERTY( Transient )
        SpriteClipPlayable _playable; ///< 현재 구간(재생 항목)이다. 스프라이트는 섞지 않으므로 하나면 된다
        PROPERTY( Transient )
        AnimationGraphPlayer _graphPlayer; ///< 시간, 반복, 끝, 다음 상태를 처리한다. 스켈레탈 애니메이터와 같은 코드다
        PROPERTY( Transient )
        AnimationNotifyDispatch _notifyDispatch; ///< 받는 쪽과 이번 틱에 울린 알림(받는 쪽이 있을 때만 모은다)
        PROPERTY( Transient )
        SpriteAnimatorLODClient _lodClient;
        Subscription            _lodRegistration; ///< LOD 클라이언트 등록 구독(`onRegister` 가 받고 `onUnregister` 가 놓는다)
        PROPERTY( Transient )
        SpriteAnimatorRewindClient _rewindClient;
        Subscription               _rewindRegistration; ///< 되감기 대상 등록 구독(`_lodRegistration` 과 같다)
        PROPERTY( Category = "Playback", DisplayName = "Current Frame", Tooltip = "Current playback frame index within the animation", Min = 0.0 )
        int32 _currentFrame{ 0 };
        PROPERTY( Category = "Playback", DisplayName = "Total Frames", Tooltip = "Frame count of the active animation, taken from the sprite clip", ReadOnly )
        int32 _totalFrames{ 1 };
        /// @brief 구간을 잡을 때 본 클립입니다. 동일성 비교만 하고 역참조하지 않습니다. 스프라이트의 클립이 바뀌면 구간을 다시 잡습니다.
        const SpriteClipAsset* _pRangeClip;
        AnimationSubsystem*    _pAnimationSystem; ///< 등록한 애니메이션 시스템(등록된 동안만 유효하다)
        PROPERTY( Transient )
        int32 _firstClipFrame; ///< 현재 구간이 시작하는 클립 프레임이다. 저장하지 않으며 클립에서 다시 잡는다
        PROPERTY( Transient )
        uint32 _updatePhase; ///< LOD 주기 위상이다. 등록한 순서로 받으며, 같은 주기의 애니메이터가 한 프레임에 몰리지 않게 한다
        PROPERTY( Category = "Playback", DisplayName = "Frame Rate", Tooltip = "Playback speed in FPS for frames without their own duration", Min = 1.0, Max = 120.0,
                  Units = fps )
        float32 _frameRate{ kDefaultFrameRate }; ///< 4 바이트 칸끼리 둔다 - 8 바이트 정렬 칸 앞이면 구멍이 생긴다
        PROPERTY( Transient )
        AnimationLODState _lodState; ///< 마지막 LOD 판정
        PROPERTY( Category = "Playback", DisplayName = "Loop Mode", Tooltip = "What playback does when reaching the end (Once or Loop; PingPong is rejected at begin play)" )
        LoopMode _loopMode{ LoopMode::Once };
        PROPERTY( Transient )
        uint8 _bPlaying : 1;
        PROPERTY( Transient )
        uint8 _bPaused : 1;
        PROPERTY( Transient )
        uint8 _bGraphLoaded : 1;
        PROPERTY( Transient )
        uint8 _bRootWarned : 1; ///< 이번 재생에서 "루트 스프라이트에는 키를 적용하지 않는다"를 알렸다
        PROPERTY( Transient )
        uint8 _bRangeChanged : 1; ///< 구간을 다시 잡았다. 다음에 받는 쪽에 넘길 때 `_bRestarted` 를 켠다
        PROPERTY( Transient )
        uint8                  _bFrameStale : 1; ///< LOD 로 건너뛰어 스프라이트의 프레임이 `_currentFrame` 과 다를 수 있다
        [[maybe_unused]] uint8 _reserved    : 1;
    };
} // namespace sw
