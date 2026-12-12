/**
 * @file AnimationPlayer.h
 * @brief 재생할 것(`IAnimationPlayable`) 두 슬롯을 크로스페이드하는 플레이어, 동기 그룹, 상태 기계 파라미터입니다. 2D 와 3D 가 함께 씁니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/AnimationCore/IAnimationPlayable.h"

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
        PROPERTY( RuntimeState, Units = s )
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
         * @brief @p state 로 두 슬롯과 페이드를 되돌립니다. 이름은 @p source 로 다시 찾습니다. 못 찾은 이름이나 범위 밖 값(NaN · 음수 시각 · 페이드)이 있으면 false 이고 플레이어는 그대로입니다.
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
    /**
     * @enum AnimationParameterKind
     * @brief 상태 기계 파라미터의 종류입니다(그래프 XML `<parameter kind="…">`). 유니티 `AnimatorControllerParameterType` 의 Float · Bool · Trigger 자리입니다.
     */
    ENUM()
    enum class AnimationParameterKind : uint8
    {
        Float = 0,
        Bool,
        Trigger, ///< 켜 두면 그것을 조건으로 쓴 전이가 일어날 때 꺼진다
    };

    using AnimationParameterHash = decltype( hashed_string::computeHash( {} ) ); ///< 이름 해시 형식(`hashed_string::hash_type` 은 비공개라 반환 형식으로 받는다)

    /**
     * @brief 형식이 붙은 파라미터 키입니다. 쓰는 쪽이 `static constexpr AnimationFloatParameter kMove{ "Move" };` 로 한 번 선언하고 그 상수로만 읽고 쓴다.
     * @details 유니티 `Animator.StringToHash` 로 미리 구해 둔 id, 언리얼 AnimInstance 변수 자리다. 종류가 형식이라 트리거를 실수 값으로 쓰는 호출은 컴파일되지 않는다.
     *          해시는 컴파일 때 구한다(`hashed_string::computeHash` 와 `getHash` 는 같은 값).
     */
    template <AnimationParameterKind TKind>
    struct AnimationParameterKey
    {
        static constexpr AnimationParameterKind kKind = TKind;

        const utf8*            _pName;
        AnimationParameterHash _hash;

        template <size_t N>
        constexpr AnimationParameterKey( const utf8 ( &name )[N] )
            : _pName{ name }
            , _hash{ hashed_string::computeHash( std::basic_string_view<utf8>{ name, N - 1 } ) }
        {
        }
    };
    using AnimationFloatParameter   = AnimationParameterKey<AnimationParameterKind::Float>;
    using AnimationBoolParameter    = AnimationParameterKey<AnimationParameterKind::Bool>;
    using AnimationTriggerParameter = AnimationParameterKey<AnimationParameterKind::Trigger>;

    /** @brief 상태 기계 파라미터 하나(이름 · 종류 · 값)입니다. 그래프의 선언(`AnimationGraphAsset::_listParameter`)에서는 값이 기본값입니다. */
    REFLECT()
    struct SW_API AnimationParameterEntry
    {
        REFLECT_BODY();

        PROPERTY( RuntimeState )
        hashed_string _name;
        PROPERTY( RuntimeState )
        float32 _value{ 0.0f }; ///< 불과 트리거는 0 · 1 이다
        PROPERTY( RuntimeState )
        AnimationParameterKind _kind{ AnimationParameterKind::Float };
    };

    /**
     * @class AnimationParameterSet
     * @brief 상태 기계 파라미터입니다. 그래프가 선언한 키만 칸이 있고(`declare`), 코드는 형식 키로만 읽고 쓴다.
     * @details 유니티 Animator 파라미터 · 언리얼 AnimInstance 변수처럼 키 목록은 에셋이 정한다. 선언에 없는 키를 코드가 쓰면 오류 로그와 어설트다(모르는 이름을 더하지 않는다).
     *          그래프가 아직 선언하지 않은 동안(비동기 로드 중)의 읽기 · 쓰기는 오류 없이 0 · 버림이다.
     *          그래프가 이름으로 부르는 키(전이 조건 · 블렌드 축 · 레이어 가중치 · 포즈 노드)는 로드에서 선언과 대조했다.
     *          값 목록이 상태 칸이라 주인의 상태 칸으로 들어가면 리플레이 키 · 세이브 · 상태 해시가 같은 값을 싣는다(`HealthStateMachine` 과 같은 꼴).
     */
    REFLECT()
    class SW_API AnimationParameterSet
    {
    public:
        REFLECT_BODY();

        AnimationParameterSet() = default;

        /**
         * @brief 키 목록을 @p listDeclared 로 바꿉니다. 이미 있던 같은 이름 · 종류의 값은 남기고(되살린 값) 새 키는 선언의 기본값입니다.
         * @return 같은 이름이 다른 종류로 두 번 나오면 오류를 남기고 false 입니다(앞의 선언이 남는다).
         */
        [[nodiscard]] bool declare( const vector<AnimationParameterEntry>& listDeclared );
        /** @brief 값을 모두 선언의 기본값으로 되돌립니다(풀 반환). 선언은 남습니다. */
        void resetToDefaults()
        {
            _listEntry = _listDeclared;
            _listPendingByName.clear(); // 앞 생에서 선언 전에 쓴 값이 다음 생으로 넘어가지 않게
        }

        void    set( const AnimationFloatParameter& key, float32 value ) { store( key._hash, key._pName, AnimationParameterKind::Float, value ); }
        void    set( const AnimationBoolParameter& key, bool bValue ) { store( key._hash, key._pName, AnimationParameterKind::Bool, bValue ? 1.0f : 0.0f ); }
        float32 get( const AnimationFloatParameter& key ) const { return load( key._hash, key._pName, AnimationParameterKind::Float ); }
        bool    get( const AnimationBoolParameter& key ) const { return load( key._hash, key._pName, AnimationParameterKind::Bool ) != 0.0f; }
        /** @brief 트리거를 켭니다. 그것을 조건으로 쓴 전이가 일어나면 꺼집니다. */
        void fire( const AnimationTriggerParameter& key ) { store( key._hash, key._pName, AnimationParameterKind::Trigger, 1.0f ); }
        /** @brief 트리거가 켜져 있으면(아직 전이가 쓰지 않았으면) true 입니다. */
        bool isFired( const AnimationTriggerParameter& key ) const { return load( key._hash, key._pName, AnimationParameterKind::Trigger ) != 0.0f; }

        // 아래는 데이터가 이름으로 부르는 키다. 그래프 안의 이름은 로드에서 선언과 대조했다.
        /** @brief 선언한 키 @p name 의 값입니다(불 · 트리거는 0 · 1). 선언에 없으면 오류 로그와 어설트이고 0 입니다. */
        float32 getValueByName( const hashed_string& name ) const;
        /** @brief 트리거 @p name 을 끕니다(전이가 썼다). */
        void consumeTriggerByName( const hashed_string& name );
        /**
         * @brief 수치 키(실수 · 불) @p name 에 @p value 를 둡니다(불은 0 이 아니면 1). 선언에 없거나 트리거면 오류를 남기고 false 입니다. 컴포넌트 데이터에 적힌 이름이 쓴다.
         * @details 선언 전에 쓰면 값을 보관했다가 `declare` 가 적용하고 true 입니다 — 이름 쓰기는 스폰 때 한 번 쓰는 값이라(틱마다 다시 쓰는 형식 키와 달리) 버리면 영영 기본값에 남는다.
         */
        [[nodiscard]] bool setNumberByName( const hashed_string& name, float32 value );
        /** @brief 선언한 키 목록입니다(값은 지금 값). 디버거가 읽는다. */
        const vector<AnimationParameterEntry>& getEntries() const { return _listEntry; }

    private:
        optional<uint32>         findIndex( AnimationParameterHash hash, AnimationParameterKind kind ) const;
        AnimationParameterEntry* findEntryByName( const hashed_string& name );
        void                     store( AnimationParameterHash hash, const utf8* pName, AnimationParameterKind kind, float32 value );
        float32                  load( AnimationParameterHash hash, const utf8* pName, AnimationParameterKind kind ) const;

    private:
        PROPERTY( RuntimeState )
        vector<AnimationParameterEntry> _listEntry; ///< 선언 차례의 지금 값. 키가 몇 개뿐이라 해시 비교로 훑는 쪽이 해시 표보다 싸다(`Blackboard` 와 같다)
        PROPERTY( Transient )
        vector<AnimationParameterEntry> _listDeclared; ///< 선언과 기본값(`resetToDefaults`). 그래프에서 오므로 상태로 싣지 않는다
        PROPERTY( Transient )
        vector<AnimationParameterEntry> _listPendingByName; ///< 선언 전에 이름으로 쓴 수치(`setNumberByName`) — `declare` 가 적용하고 비운다
        /// 그래프가 선언을 마쳤는지(`declare`). 그래프는 시작에서 비동기로 읽혀 그 전의 틱도 값을 쓴다 — 그때 쓴 값은 버리고 오류로 보지 않는다(언리얼 AnimInstance 가 초기화 전 변수 쓰기를 무시하는 자리)
        PROPERTY( Transient )
        uint8 _bDeclared{ SW_FALSE };
    };
} // namespace sw
