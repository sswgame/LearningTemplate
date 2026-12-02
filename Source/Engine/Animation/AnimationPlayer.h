/**
 * @file AnimationPlayer.h
 * @brief 재생할 것(`IAnimationPlayable`) 두 슬롯을 크로스페이드하는 플레이어, 동기 그룹, 상태 기계 파라미터입니다. 2D 와 3D 가 함께 씁니다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Duration.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Animation/IAnimationPlayable.h"

namespace sw
{
    class IAnimationPlayableSource;

    /**
     * @struct AnimationSlotState
     * @brief 재생 슬롯 하나의 되살릴 값입니다. 재생할 것은 이름으로 싣고, 되살릴 때 재생할 것 풀이(`IAnimationPlayableSource`)로 다시 찾습니다.
     */
    REFLECT()
    struct SW_API AnimationSlotState
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        hashed_string _name; ///< 재생할 것의 이름(빈 슬롯이면 빈 이름)
        PROPERTY( RuntimeState )
        float32 _time{ 0.0f };
        PROPERTY( RuntimeState )
        LoopMode _loopMode{ LoopMode::Once };
        PROPERTY( RuntimeState )
        uint8                  _bFresh   : 1; ///< 다음 걸음이 지금 시각을 포함한다(`AnimationClipCursor::isFresh`)
        [[maybe_unused]] uint8 _reserved : 7;

        AnimationSlotState()
            : _bFresh{ SW_TRUE }
            , _reserved{ 0 }
        {
        }
    };

    /**
     * @struct AnimationPlayerState
     * @brief `AnimationPlayer` 의 되살릴 값입니다(두 슬롯과 페이드 경과). 끊김 · inertialization 횟수는 포즈를 내는 쪽이 본 값과 견주는 세기라 싣지 않는다.
     */
    REFLECT()
    struct SW_API AnimationPlayerState
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        AnimationSlotState _current;
        PROPERTY( RuntimeState )
        AnimationSlotState _next;
        PROPERTY( RuntimeState )
        Duration _fadeSeconds{};
        PROPERTY( RuntimeState )
        float32 _fadeElapsed{ 0.0f };
    };

    /**
     * @class AnimationPlayer
     * @brief 현재 슬롯과 다음 슬롯(크로스페이드 대상)을 가집니다. 시간을 흘리고, 지나간 알림을 섞임 가중치와 함께 모읍니다.
     * @details 무엇을 샘플하는지(스프라이트 프레임, 본 포즈)는 모른다. 호출하는 쪽이 슬롯의 재생할 것, 시각, 가중치로 샘플한다.
     *          페이드가 끝나면 다음 슬롯이 현재 슬롯이 된다. 속도는 0 이상이다(역재생은 지원하지 않는다).
     */
    class SW_API AnimationPlayer
    {
    public:
        AnimationPlayer();

        /**
         * @brief 즉시 재생합니다(페이드 없음). nullptr 이면 멈춥니다. `PingPong` 은 못 하므로 오류를 남기고 false 를 돌려주며 아무것도 바꾸지 않습니다(아래 셋도 같다).
         * @param name 재생할 것을 풀이(`IAnimationPlayableSource`)에서 찾는 이름입니다. 되살릴 값(`captureState`)이 이 이름을 싣는다 — 비우면 그 슬롯은 되살리지 못한다.
         */
        bool play( const IAnimationPlayable* pPlayable, LoopMode loopMode, const hashed_string& name = hashed_string{} );
        /** @brief @p fadeSeconds 동안 섞으며 넘어갑니다. 현재 재생이 없거나 길이가 0 이면 즉시 재생합니다. */
        bool crossfade( const IAnimationPlayable* pPlayable, Duration fadeSeconds, LoopMode loopMode, const hashed_string& name = hashed_string{} );
        /**
         * @brief 섞지 않고 바로 넘어가되, 포즈를 내는 쪽이 끊긴 순간의 차이를 @p halfLifeSeconds 반감기로 풀어 내게 합니다(inertialization).
         * @details 플레이어는 포즈를 모르므로 요청 횟수와 반감기만 남긴다. 포즈를 내는 쪽(스켈레탈 애니메이터)은 `getInertializationCount` 가 오르면
         *          `PoseInertializer::begin` 으로 직전 포즈와 새 포즈의 차이를 잡는다. 페이드 중이었으면 섞이던 슬롯은 버린다(차이가 이어 준다).
         */
        bool inertialize( const IAnimationPlayable* pPlayable, Duration halfLifeSeconds, LoopMode loopMode, const hashed_string& name = hashed_string{} );
        /** @brief 되살릴 값(슬롯의 이름 · 시각 · 반복, 페이드 경과)을 냅니다. */
        AnimationPlayerState captureState() const;
        /**
         * @brief @p state 로 두 슬롯과 페이드를 되돌립니다. 이름은 @p source 로 다시 찾습니다. 못 찾은 이름이 있으면 false 이고 플레이어는 그대로입니다.
         * @details 끊김 · inertialization 횟수는 그대로 둔다. 포즈를 내는 쪽이 되돌린 뒤 자기가 본 횟수를 지금 값으로 맞춘다.
         */
        [[nodiscard]] bool restoreState( const AnimationPlayerState& state, const IAnimationPlayableSource& source );
        /** @brief 멈추고 비웁니다. */
        void stop() { (void)play( nullptr, LoopMode::Once ); }
        /**
         * @brief 시간을 흘립니다(속도 배율 적용). 지나간 알림은 @p pOutListFired 에 덧붙입니다(선택).
         * @details 페이드 중이면 두 슬롯이 함께 흐르고, 각자 자기 가중치로 알림을 낸다.
         */
        void update( float32 deltaSeconds, vector<AnimationFiredNotify>* pOutListFired );

        /** @brief 재생 속도 배율입니다(음수는 0 으로 막습니다). */
        void    setSpeed( float32 speed ) { _speed = speed > 0.0f ? speed : 0.0f; }
        float32 getSpeed() const { return _speed; }
        /** @brief 페이드 중에 다른 페이드로 끊긴 횟수입니다. 끊길 때 섞이던 슬롯이 버려지므로, 포즈를 내는 쪽은 이 값이 오르면 직전 포즈에서 이어서 섞어야 합니다. */
        uint32 getInterruptCount() const { return _interruptCount; }
        /** @brief 현재(또는 마지막) 페이드 길이입니다. */
        Duration getFadeDuration() const { return _fadeDuration; }
        /** @brief `inertialize` 로 넘어간 횟수입니다. 포즈를 내는 쪽은 이 값이 오르면 직전 포즈에서 inertialization 을 시작합니다. */
        uint32 getInertializationCount() const { return _inertializationCount; }
        /** @brief 마지막 `inertialize` 의 반감기입니다. */
        Duration getInertializationHalfLife() const { return _inertializationHalfLife; }

        const IAnimationPlayable* getCurrentPlayable() const { return _arrSlot[0]._pPlayable; }
        const IAnimationPlayable* getNextPlayable() const { return _arrSlot[1]._pPlayable; }
        LoopMode                  getCurrentLoopMode() const { return _arrSlot[0]._loopMode; }
        LoopMode                  getNextLoopMode() const { return _arrSlot[1]._loopMode; }
        bool                      isCrossfading() const { return _arrSlot[1]._pPlayable != nullptr; }
        /** @brief 현재 슬롯이 반복 없이 끝까지 갔으면 true 입니다(재생할 것이 없어도 true). */
        bool hasFinished() const;
        /** @brief 다음 슬롯의 섞임 가중치(0..1)입니다. 페이드 중이 아니면 0 입니다. */
        float32 getBlendAlpha() const;

        float32 getCurrentTime() const { return _arrSlot[0]._cursor.getTime(); }
        float32 getNextTime() const { return _arrSlot[1]._cursor.getTime(); }
        /** @brief 현재 슬롯의 반복 방식을 바꿉니다(재생 중에도 가능합니다). `PingPong` 은 거절합니다. */
        bool setCurrentLoopMode( LoopMode loopMode );
        /** @brief 현재 슬롯의 시각을 옮깁니다(프레임 지정, 핫 리로드 복원). */
        void setCurrentTime( float32 time );
        /** @brief 현재 슬롯의 정규화 위치(0..1)를 반환합니다. */
        float32 getCurrentNormalizedTime() const;
        /** @brief 동기 그룹이 현재 슬롯(과 다음 슬롯)을 리더의 정규화 위치로 맞춥니다. */
        void setNormalizedTime( float32 normalizedTime );
        /** @brief 마지막 갱신에서 현재 슬롯이 지나간 구간을 반환합니다(루트 모션). */
        const AnimationTimeStep& getCurrentStep() const { return _arrSlot[0]._lastStep; }
        /** @brief 마지막 갱신에서 다음 슬롯이 지나간 구간을 반환합니다. */
        const AnimationTimeStep& getNextStep() const { return _arrSlot[1]._lastStep; }

    private:
        /** @brief 슬롯 하나입니다. 재생할 것, 위치, 반복, 마지막 이동 구간을 담습니다. */
        struct Slot
        {
            const IAnimationPlayable* _pPlayable{ nullptr };
            hashed_string             _name; ///< 재생할 것의 이름(`play` 의 이름 — 페이드로 슬롯을 옮겨도 함께 간다)
            AnimationClipCursor       _cursor{};
            AnimationTimeStep         _lastStep{};
            LoopMode                  _loopMode{ LoopMode::Once };
        };

        Slot     _arrSlot[2];
        Duration _fadeDuration;
        float32  _fadeElapsed;
        float32  _speed;
        Duration _inertializationHalfLife;
        uint32   _interruptCount;
        uint32   _inertializationCount;
    };
} // namespace sw

namespace sw
{
    /**
     * @struct AnimationSyncGroup
     * @brief 동기 그룹입니다. 가중치가 가장 큰 플레이어(리더)의 정규화 위치에 나머지(팔로워)를 맞춥니다(언리얼 Sync Group 의 마커 없는 위상 동기에 해당합니다).
     * @details 걷기 1.0 초와 달리기 0.7 초를 섞어도 발이 같은 위상을 딛는다. 리더의 가중치가 같으면 앞의 것이 리더다.
     */
    struct AnimationSyncGroup
    {
        /** @return 리더의 인덱스입니다. 목록이 비었으면 -1 입니다. */
        static int32 synchronize( AnimationPlayer* const* ppPlayer, const float32* pWeight, uint32 count );
    };
} // namespace sw

namespace sw
{
    /** @brief 상태 기계 파라미터 하나(이름과 값)입니다. */
    REFLECT()
    struct SW_API AnimationParameterEntry
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        hashed_string _name;
        PROPERTY( RuntimeState )
        float32 _value{ 0.0f };
    };

    /**
     * @class AnimationParameterSet
     * @brief 상태 기계 파라미터(이름 → 실수)입니다. 불은 0/1, 트리거는 한 번 쓰이면 0 으로 돌아가는 1 입니다.
     * @details 목록이 상태 칸이라 주인의 상태 칸으로 들어가면 리플레이 키 · 세이브 · 상태 해시가 같은 값을 싣는다(`HealthStateMachine` 과 같은 꼴).
     */
    REFLECT()
    class SW_API AnimationParameterSet
    {
    public:
        REFLECT_BODY();

        AnimationParameterSet() = default;

        void    setFloat( const hashed_string& name, float32 value );
        float32 getFloat( const hashed_string& name ) const;
        void    setBool( const hashed_string& name, bool bValue ) { setFloat( name, bValue ? 1.0f : 0.0f ); }
        bool    isTrue( const hashed_string& name ) const { return getFloat( name ) != 0.0f; }
        /** @brief 트리거를 켭니다. 그것을 조건으로 쓴 전이가 일어나면 꺼집니다(`consumeTrigger`). */
        void setTrigger( const hashed_string& name ) { setFloat( name, 1.0f ); }
        /** @brief 트리거를 끕니다. */
        void consumeTrigger( const hashed_string& name ) { setFloat( name, 0.0f ); }

    private:
        PROPERTY( RuntimeState )
        vector<AnimationParameterEntry> _listEntry; ///< 파라미터는 몇 개뿐이라 선형으로 찾는다
    };
} // namespace sw
