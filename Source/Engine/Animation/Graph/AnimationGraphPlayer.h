/**
 * @file AnimationGraphPlayer.h
 * @brief 애니메이션 그래프 에셋(`AnimationGraphAsset`)을 상태 기계로 실행합니다. 노드는 상태이고 링크는 전이(조건 또는 "끝나면 다음")입니다. 2D 와 3D 가 함께 씁니다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Animation/AnimationPlayer.h"

namespace sw
{
    enum class AnimationBlendMode : uint8;

    struct AnimationGraphLink;
    struct AnimationGraphNode;

    class AnimationGraphAsset;

    /**
     * @class IAnimationPlayableSource
     * @brief 상태(노드) 이름을 재생할 것으로 풉니다. 스프라이트 애니메이터는 클립의 이름 붙은 구간을, 스켈레탈 애니메이터는 클립 집합을 줍니다.
     */
    class SW_API IAnimationPlayableSource
    {
    public:
        IAnimationPlayableSource()                                             = default;
        virtual ~IAnimationPlayableSource()                                    = default;
        IAnimationPlayableSource( const IAnimationPlayableSource& )            = default;
        IAnimationPlayableSource& operator=( const IAnimationPlayableSource& ) = default;

        /** @brief 이름의 재생할 것입니다. 없으면 nullptr 입니다. 돌려준 것은 다음 `findPlayable` 까지 살아 있어야 합니다. */
        virtual const IAnimationPlayable* findPlayable( const hashed_string& name ) const = 0;
    };
} // namespace sw

namespace sw
{
    /**
     * @struct AnimationGraphPlayerState
     * @brief `AnimationGraphPlayer` 의 되살릴 값입니다(지금 상태 이름과 재생 슬롯). 노드 id 는 이름에서 다시 구한다.
     * @details 언리얼 리플레이는 몽타주 위치 · 블렌드를 복제해 되살리고(`FRepAnimMontageInfo`), 유니티 Animator 는 상태 해시 · 정규화 시각(`AnimatorStateInfo`)으로 되돌린다.
     *          여기도 포즈 버퍼 대신 상태 이름 · 슬롯 시각 · 페이드 경과를 싣고 포즈는 다음 평가가 다시 낸다.
     */
    REFLECT()
    struct SW_API AnimationGraphPlayerState
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        hashed_string _stateName;
        PROPERTY( RuntimeState )
        AnimationPlayerState _player;
    };

    /**
     * @class AnimationGraphPlayer
     * @brief 현재 상태 하나와 그 재생(`AnimationPlayer`)을 가집니다. 그래프가 없으면 이름으로 바로 재생하는 단순 플레이어입니다.
     * @details 매 갱신은 다음 순서로 진행한다. (1) 현재 상태에서 나가는 조건 링크 중 참인 첫 것으로 넘어간다(트리거는 끈다). (2) 시간을 흘린다.
     *          (3) 현재 상태가 반복 없이 끝났으면 조건 없는 첫 링크("끝나면 다음")로 넘어간다. 넘어갈 때는 링크의 블렌드(없으면 기본값)로
     *          크로스페이드하고(링크의 "blend_mode" 가 inertialization 이면 섞지 않고 넘어가며 반감기를 `AnimationPlayer::inertialize` 로 남긴다), 반복은 노드의 "loopMode" 를 따른다. "loopMode" 가 없으면 조건 전이는 재생할 것의 기본값을, "끝나면 다음"으로 들어온 상태는
     *          반복하지 않음을, 직접 재생은 호출한 쪽의 값을 쓴다.
     *          재생할 것이 없는 상태로 넘어가면 재생을 비운다. 이름은 새 상태를 말하는데 포즈는 이전 상태인 일이 없게 하려는 것이다.
     */
    class SW_API AnimationGraphPlayer
    {
    public:
        AnimationGraphPlayer();

        /** @brief 그래프를 지정합니다(참조만 하므로 호출하는 쪽이 수명을 책임집니다). nullptr 이면 이름으로 바로 재생합니다. 재생을 멈춥니다. */
        void setGraph( const AnimationGraphAsset* pGraph );
        /** @brief 상태 이름 → 재생할 것 풀이를 겁니다(빌립니다). */
        void setPlayableSource( const IAnimationPlayableSource* pSource ) { _pSource = pSource; }
        /** @brief 넘어갈 때 쓰는 기본 크로스페이드 길이입니다. 음수는 0 으로 막습니다. */
        void setDefaultBlendSeconds( Duration seconds ) { _defaultBlendSeconds = seconds > Duration::zero() ? seconds : Duration::zero(); }

        /**
         * @brief 상태로 넘어가 재생합니다. 이름이 비었으면 진입 노드, 그래프에 없는(또는 그래프가 없는) 이름이면 그 이름을 전이 없이 바로 재생합니다.
         * @param blendSeconds 0 이면 즉시, 아니면 그만큼 크로스페이드합니다.
         * @return 재생할 것을 찾았으면 true 입니다(못 찾아도 상태 이름은 옮깁니다).
         */
        bool play( const hashed_string& stateName, LoopMode loopMode, Duration blendSeconds );
        /**
         * @brief 재생할 것을 직접 주어 상태로 들어갑니다(해석을 거치지 않고 크로스페이드 없이). 이름이 그래프 노드면 그 노드의 전이를 따릅니다.
         * @details 이름 하나가 곧 클립 하나가 아닌 쪽(스프라이트의 "클립 전체" 구간, 시퀀서)이 쓴다.
         */
        void playPlayable( const hashed_string& stateName, const IAnimationPlayable* pPlayable, LoopMode loopMode );
        /** @brief 멈추고 상태를 비웁니다. */
        void stop();
        /** @brief 조건 전이 → 시간 → "끝나면 다음" 순서로 한 걸음 갑니다(클래스 설명). */
        void update( float32 deltaSeconds, AnimationParameterSet* pParameter, vector<AnimationFiredNotify>* pOutListFired );
        /** @brief "끝나면 다음" 링크로 바로 넘어갑니다. 더 없으면 false 입니다. */
        bool advance();
        /** @brief 되살릴 값(상태 이름 · 재생 슬롯)을 냅니다. */
        AnimationGraphPlayerState captureState() const;
        /** @brief @p state 로 되돌립니다. 재생할 것은 걸어 둔 풀이(`setPlayableSource`)로 다시 찾고, 풀이가 없거나 못 찾은 이름이 있으면 false 이며 그대로입니다. */
        [[nodiscard]] bool restoreState( const AnimationGraphPlayerState& state );

        const hashed_string& getCurrentStateName() const { return _currentStateName; }
        /** @brief 지금 노드 id 입니다. 그래프 밖이면 0 입니다. */
        uint32                     getCurrentNodeID() const { return _currentNodeID; }
        AnimationPlayer&           getPlayer() { return _player; }
        const AnimationPlayer&     getPlayer() const { return _player; }
        const AnimationGraphAsset* getGraph() const { return _pGraph; }

    private:
        /** @brief 링크가 정한 방식(크로스페이드 길이 또는 inertialization 반감기)으로 노드로 넘어갑니다. @p loopWhenUnspecified 는 노드에 "loopMode" 가 없을 때의 반복 방식이고, 비면 재생할 것의 기본값입니다. */
        bool enterNodeThroughLink( const AnimationGraphNode& node, const AnimationGraphLink& link, optional<LoopMode> loopWhenUnspecified );
        /** @brief 노드로 넘어갑니다. 크로스페이드에서 @p blendSeconds 가 비면 기본값입니다. inertialization 이면 @p blendSeconds 는 반감기입니다. */
        bool enterNode( const AnimationGraphNode& node, optional<LoopMode> loopWhenUnspecified, AnimationBlendMode blendMode, optional<Duration> blendSeconds );
        /** @brief 이름으로 재생할 것을 찾아 재생(크로스페이드 또는 inertialization)합니다. */
        bool startPlayable( const hashed_string& name, LoopMode loopMode, AnimationBlendMode blendMode, Duration blendSeconds );

    private:
        AnimationPlayer                 _player;
        hashed_string                   _currentStateName;
        const AnimationGraphAsset*      _pGraph;
        const IAnimationPlayableSource* _pSource;
        uint32                          _currentNodeID;
        Duration                        _defaultBlendSeconds;
    };
} // namespace sw
