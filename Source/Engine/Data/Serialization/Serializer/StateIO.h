/**
 * @file StateIO.h
 * @brief 런타임 상태(세이브 · 핫 리로드 · 스냅숏)를 함수 하나로 쓰고 읽는 양방향 직렬화 입구를 정의합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimePointFwd.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Foundation/Reflection/ReflectionFwd.h"

#include <type_traits>
#include <utility>

namespace sw
{
    struct GameClockTag;
    template <typename TClockTag>
    struct CountdownT;
    using Countdown = CountdownT<GameClockTag>;
    struct DeterministicRandom32;
    struct FixedStepTimer;
    class FlagName;
    struct int2;
    struct Radians;
    struct RateAccumulator;
    struct ReflectTypeName;
    struct StateFormatDesc;
    struct TagID;
    struct TypeInfo;
    class ValidationContext;

    class Component;
    class StateIO;

    namespace internal
    {
        /** @brief @p T 가 공개 `REFLECT_BODY` 를 둔 반사 형식인지 봅니다. 반사 구조체 칸은 `reflected` 가 안쪽 칸으로 싣는다(본문을 private 에 둔 반사 클래스는 여기서 못 보지만, 잎 판정이 반사 구조체를 코덱보다 먼저 가른다). */
        template <typename T, typename = void>
        struct HasReflectBody : std::false_type
        {
        };
        template <typename T>
        struct HasReflectBody<T, std::void_t<decltype( std::declval<const T&>().swReflectSelf() )>> : std::true_type
        {
        };

        /** @brief 시퀀스 칸의 원소 형식을 꺼내기 위해 `value_type` 이 있는지 봅니다. */
        template <typename T, typename = void>
        struct HasValueType : std::false_type
        {
        };
        template <typename T>
        struct HasValueType<T, std::void_t<typename T::value_type>> : std::true_type
        {
        };

        /** @brief `StateIO` 의 칸이 받는 형식인지 봅니다. */
        struct StateTypeUtil
        {
            /**
             * @brief 리플렉션 형식 @p T 의 정규 이름입니다(`ReflectTypeName::typeFullyQualifiedName`).
             * @details 이름 형식을 @p T 에 매어 인스턴스화까지 미룬다. 리플렉션 칸(`reflected` · `reflectedAs` · `writeReflectedHeader<T>`)을 부르는 TU 만 몸체(ReflectTypeName.h)를 읽고,
             *          상태 칸만 쓰는 TU(470 여)는 이름 파서를 끌지 않는다.
             */
            template <typename T>
            static hashed_string getTypeFullyQualifiedName()
            {
                using TReflectTypeName = std::conditional_t<( sizeof( T ) > 0 ), ReflectTypeName, T>;
                return TReflectTypeName::template typeFullyQualifiedName<T>();
            }

            /** @brief @p T 가 자기 상태 코덱을 가진 값 형식인지입니다. `serializeState` 가 있는 위층 형식이거나 `StateIO::value` 오버로드가 있는 Core 형식입니다. */
            template <typename T>
            static constexpr bool isStateValue()
            {
                if constexpr ( std::is_class_v<T> == false || HasReflectBody<T>::value )
                {
                    return false;
                }
                else
                {
                    return HasSerializeState<T>::value || std::is_same_v<T, FlagName> || std::is_same_v<T, Countdown> || std::is_same_v<T, FixedStepTimer> || std::is_same_v<T, RateAccumulator> ||
                           std::is_base_of_v<DeterministicRandom32, T>;
                }
            }

            /**
             * @brief @p T 의 칸을 상태 바이트(`reflected` · `reflectedAs`)로 실어도 되는지입니다. 컴포넌트는 `Component::kStateBytesRoot` 를 켠 형식만 된다.
             * @details `Component` 는 불완전 형식으로 충분하다(`is_base_of` 는 파생 쪽만 완전하면 된다). 컴포넌트 파생인 @p T 가 완전하면 `Component` 도 완전하다.
             */
            template <typename T>
            static constexpr bool isStateBytesCarried()
            {
                if constexpr ( std::is_base_of_v<Component, T> )
                    return T::kStateBytesRoot;
                else
                    return true;
            }
        };

    } // namespace internal

    /**
     * @class StateIO
     * @brief 형식마다 `void serializeState( StateIO& io )` 하나로 쓰기와 읽기를 함께 적게 하는 아카이브 앞문입니다. 쓰기 · 읽기 칸 순서가 어긋날 수 없습니다.
     * @details 언리얼 `Serialize( FArchive& )` 의 양방향 `Ar << x` 자리다(기억에 의존).
     *          칸은 리플렉션으로 선언하는 것이 기본이다: `REFLECT()` 형식의 `PROPERTY( RuntimeState )` 칸을 `reflected` 가 선언 순서로 싣고(유니티 `[SerializeField]` ·
     *          언리얼 `UPROPERTY( SaveGame )` 자리), 판은 타입의 `REFLECT( Version = N )` 과 칸 배치 해시가 정한다. 손으로 칸마다 `value` 를 부르면 멤버를 더하고 빠뜨린 칸이
     *          핫 리로드 · 롤백 뒤 조용히 기본값이 되고, 순서를 바꾸고 판을 안 올리면 옛 바이트를 틀리게 읽었다. 손 본문은 리플렉션 밖 값(포인터 ↔ id, 리플렉션이 아닌 형식,
     *          칸 사이의 검사)만 `reflected` 뒤에 더한다.
     *
     *          규칙은 다음과 같다.
     *          - 실패는 아카이브의 끈적한 오류 하나다(`validate` 가 거기에 남긴다). `serializeState` 는 값을 돌려주지 않으므로 실패한 읽기를 성공으로 돌려줄 길이 없다.
     *            뒤따르는 코드가 깨진 값으로 범위를 넘을 수 있으면 `if ( io.validate( … ) == false ) return;` 으로 바로 나간다.
     *          - `validate` 는 읽을 때만 거절한다. 쓸 때도 식은 평가되므로, 쓸 때 없는 포인터(읽을 때만 필수인 카탈로그)를 보는 식은 `if ( io.isReading() )` 안에 둔다.
     *          - 값으로 구한 칸은 지역 변수에 지금 값을 넣고 `io.value( local )` 뒤 `if ( io.isReading() )` 에서 되돌린다. 쓰기 쪽은 그 값을 그대로 쓴다.
     *          - 반쯤 읽은 상태를 남기지 않는 일은 입구가 맡는다. `SW_DECLARE_STATE_IO` 의 `readState` 가 사본에 읽고 끝까지 맞으면 옮긴다(`readAtomic`).
     *            사본을 만들 수 없는 형식과 프레임마다 도는 경로만 `SW_DECLARE_STATE_IO_IN_PLACE` 를 쓴다 — 그때는 형식이 지역 변수에 읽어 원자성을 스스로 지킨다.
     *          - 형식 안의 형식은 `io.value( _child )` 로 부른다. 바깥 사본 하나로 원자성이 끝나 안쪽은 사본을 또 만들지 않는다.
     *
     *          바이트 약속: 칸은 `Archive` 의 `<<` · `>>` 그대로 놓이고 개수는 uint32 다. 이름은 길이가 붙은 글자이고 빈 이름은 빈 글이다.
     *          `remainingBytes` 만 길이 없이 형식 끝에 붙는다.
     *          손으로 `writeState` · `readState` 를 짝지어 쓰는 모양과, 이름이 다른 상태 바이트 함수(세이브 몫 · 리플레이 키 · 되감기 키)가 `ByteOrderCodec` · `ByteReader` 로
     *          칸을 손으로 맞추는 모양은 린트(`code-patterns` 의 `statePair`)가 막는다. 그런 함수는 값 형식 하나에 `SW_DECLARE_STATE_IO` 를 달아 싣는다.
     */
    class SW_API StateIO final : public StateIOBase
    {
    public:
        /** @brief `readSection` 이 읽은 구간 하나입니다. 본문은 읽은 바이트를 가리키는 읽기 전용 보기입니다. */
        struct Section
        {
            Archive _body{};
            uint32  _tag{ 0 };
            uint32  _version{ 0 };
        };

        /** @brief 방향은 @p archive 의 모드가 정합니다(`Archive::isReadMode`). */
        explicit StateIO( Archive& archive )
            : _pArchive{ &archive }
            , _pSourceArchive{ &archive }
            , _pUpgradedArchive{}
            , _nestedDepth{ 0 }
            , _bReading{ static_cast<uint8>( archive.isReadMode() ? SW_TRUE : SW_FALSE ) }
        {
        }
        /** @brief 판을 올려 읽었으면(`header`) 올린 바이트의 오류와 남은 바이트를 원래 아카이브에 돌려줍니다 — 부르는 쪽의 `getRemainingBytes` · `isOk` 검사가 그대로 맞는다. */
        ~StateIO();
        StateIO( const StateIO& )            = delete;
        StateIO& operator=( const StateIO& ) = delete;

        bool isReading() const { return _bReading != SW_FALSE; }
        bool isWriting() const { return _bReading == SW_FALSE; }
        bool isOk() const { return _pArchive->isOk(); }
        /** @brief 코덱이 따로 있는 칸(넷 코덱 바이트, 리플렉션 직렬화)이 아카이브를 직접 볼 때 씁니다. `header` 가 판을 올리면 올린 바이트로 바뀌므로 `header` 뒤에 받습니다. */
        Archive& getArchive() { return *_pArchive; }

        /** @brief 칸 하나를 씁니다 · 읽습니다. `serializeState` 가 있는 형식은 그것을 부르고, 나머지는 `Archive` 연산자가 받는 형식이어야 합니다. 열거는 `enumValue` 나 `valueAs` 로 저장 폭을 적습니다. */
        template <typename T>
        void value( T& inoutValue )
        {
            static_assert( std::is_enum_v<T> == false, "열거는 enumValue 또는 valueAs 로 저장 폭을 적는다" );
            if constexpr ( HasSerializeState<T>::value )
            {
                ++_nestedDepth;
                inoutValue.serializeState( *this );
                --_nestedDepth;
            }
            else if constexpr ( std::is_base_of_v<DeterministicRandom32, T> )
            {
                valueRandom( inoutValue ); // 파생 형식(`DeterministicRandom32`)은 템플릿이 겹지기 전에 기반으로 넘긴다
            }
            else if ( isReading() )
            {
                *_pArchive >> inoutValue;
            }
            else
            {
                *_pArchive << static_cast<const T&>( inoutValue );
            }
        }
        /**
         * @brief 게임 오브젝트 id 입니다. 바이트는 `value` 와 같고, 읽을 때 아카이브의 표(`Archive::setObjectIDRemap`)로 지금 id 로 옮깁니다.
         * @details 다른 실행의 세이브는 id 를 새로 매긴다. 오브젝트 id 를 `value` 로 실으면 남의 오브젝트를 가리킨다.
         */
        void objectID( uint64& inoutObjectID );
        /**
         * @brief `value` 로 실은 id 를 알립니다. id 인지가 뒤 칸에 달린 자리(`CaptureSeat::_key` · 감지 대상)가 부릅니다.
         * @details 읽기에서는 표로 지금 id 로 옮기고, 쓰기에서는 값을 바꾸지 않고 아카이브의 기록(`Archive::setObjectIDRecord`)에 더합니다. 읽는 쪽과 쓰는 쪽에서 모두 불러야 합니다.
         */
        void remapObjectID( uint64& inoutObjectID ) const;
        /** @brief 이름입니다. 길이가 붙은 글자로 놓입니다. */
        void value( hashed_string& inoutName );
        /** @brief 태그입니다(`declaredName`). */
        void value( TagID& inoutTag );
        /** @brief 게임 플래그입니다(`declaredName`). 상태 칸의 값 형식 코덱도 이것이다(`findStateValue`). */
        void value( FlagName& inoutFlag );
        /**
         * @brief 선언 표의 이름(`TagID` · `FlagName`)입니다. 표 철자를 이름 글로 놓고, 읽을 때 그 표에 없는 이름이면 오류를 남기고 읽기를 거절합니다. 빈 이름은 빈 이름입니다.
         * @details 언리얼 `FGameplayTag` 의 SaveGame 직렬화처럼 이름으로 싣는다(해시로 실으면 표가 바뀐 뒤 다른 이름으로 읽힌다). 없는 이름을 빈 이름으로 바꿔 읽지 않는다 —
         *          빠진 태그 · 플래그가 조용히 "없음" 으로 읽히면 저장한 진행이 말없이 사라진다. 형식의 표(`TName::Registry`)는 부르는 TU 가 include 한다.
         *          칸 하나만 경고하고 버리는 곳은 `GameFlags::serializeState` 의 플래그 칸뿐이다. 플래그 칸은 이름 · 값 쌍이 서로 묶이지 않고 빠진 플래그는 기본값 0 과 같다.
         *          조건 인자 · 진영 같은 단일 칸은 비우면 뜻이 바뀌고, 태그 집합은 능력 효과 · 태그 개수와 묶여 있어 한 칸만 빼면 서로 어긋난다. 그래서 그 둘은 거절한다.
         */
        template <typename TName>
        void declaredName( TName& inoutName )
        {
            hashed_string name = inoutName.isValid() ? hashed_string( inoutName.getString() ) : hashed_string{};
            value( name );
            if ( isReading() == false || isOk() == false )
                return;
            if ( name.empty() )
            {
                inoutName = TName{};
                return;
            }
            const auto found = TName::Registry::find( name.view() );
            if ( found.has_value() == false )
            {
                rejectUndeclaredName( name );
                return;
            }
            inoutName = *found;
        }
        /**
         * @brief 저장 글 하나로 싣는 값(`T::toText` · `T::assign` — 에셋 참조 · 데이터 경로)입니다. 글 처리기(`SerializeContext::registerTextValue`)와 같은 글을 놓고 같은 풀기로 읽으며, 풀 수 없는 글이면 읽기를 거절합니다.
         * @details 값 형식의 `serializeState( TStateIO& )` 가 이것 하나를 부른다 — 형식 인자로 받아 그 머리가 `StateIO.h` 를 끌지 않는다.
         */
        template <typename T>
        void textValue( T& inoutValue )
        {
            string text = inoutValue.toText();
            value( text );
            if ( isReading() )
                validate( inoutValue.assign( text ) );
        }
        /** @brief 글자입니다. 길이가 붙은 글자로 놓입니다. */
        void value( string& inoutText );
        void value( int2& inoutValue );
        /** @brief 각입니다. 라디안 float32 로 놓습니다(실수 칸과 같은 유한 검사). */
        void value( Radians& inoutValue );
        /** @brief 시간 길이입니다. int64 나노초 한 칸으로 놓고 음수도 싣습니다. 음수를 거절할 칸은 부르는 쪽이 `validate` 로 봅니다. */
        void value( Duration& inoutValue );
        /** @brief 시각입니다. 그 형식의 틱 수를 int64 한 칸으로 놓습니다. 틱 단위는 형식이 정합니다. */
        template <typename TClockTag, int64 kTickNanoseconds>
        void value( TimePoint<TClockTag, kTickNanoseconds>& inoutValue )
        {
            int64 tickCount = inoutValue.count();
            value( tickCount );
            if ( isReading() )
                inoutValue = TimePoint<TClockTag, kTickNanoseconds>{ tickCount };
        }
        /** @brief 없을 수 있는 값입니다(마지막으로 받은 걸음 같은 "아직 없음"). 있음 깃발(0 · 1)을 놓고, 있을 때만 그 값을 잇습니다. */
        template <typename T>
        void value( optional<T>& inoutValue )
        {
            uint8 bHasValue = inoutValue.has_value() ? SW_TRUE : SW_FALSE;
            flag( bHasValue );
            if ( isReading() )
            {
                if ( bHasValue == SW_FALSE || isOk() == false )
                {
                    inoutValue.reset();
                    return;
                }
                inoutValue.emplace();
            }
            if ( inoutValue.has_value() )
                value( *inoutValue );
        }
        /**
         * @brief 형식의 마지막 칸인 바깥 스트림입니다. 쓸 때는 길이 없이 붙이고, 읽을 때는 남은 바이트를 모두 받습니다. 뒤에 칸을 두지 않습니다(읽을 칸이 남지 않는다).
         * @details 제 끝과 잘림을 스스로 아는 바깥 라이브러리 스트림(Jolt `StateRecorder`)을 품을 때 쓴다. 그 스트림의 깨짐은 라이브러리가 되돌려 보아야 알므로
         *          길이를 또 붙이지 않는다. 품은 바이트 전체는 바깥 칸(`vector<uint8>`)이 이미 길이로 감싼다.
         */
        void remainingBytes( vector<uint8>& inoutBytes );
        /** @brief 남은 시간을 그대로 놓습니다. 음수 늦음까지 있어야 복원한 뒤 같은 발생 시각이 나옵니다. NaN 은 거절합니다. */
        void value( Countdown& inoutCountdown );
        /** @brief 고정 걸음 타이머의 남은 시간만 놓습니다. 걸음과 상한은 설정이 정하므로 @p inoutTimer 는 설정된 타이머여야 합니다. 음수와 한 프레임 상한을 넘는 값을 거절합니다. */
        void value( FixedStepTimer& inoutTimer );
        /** @brief 아직 정수가 되지 않은 누적 양입니다. 0..1 밖을 거절합니다. */
        void value( RateAccumulator& inoutAccumulator );

        /**
         * @brief @p inoutObject 의 리플렉션 상태 칸(`PROPERTY( RuntimeState )`, 기반부터 선언 순서)을 씁니다 · 읽습니다. `serializeState` 의 기본 본문입니다.
         * @details 머리는 타입의 판(`REFLECT( Version = N )`, 없으면 0)과 칸 배치 해시(`computeReflectedLayoutHash`)다. 읽을 때
         *          - 판이 옛것이면 그 타입의 패치 사슬(`SW_TYPE_VERSION_PATCH`)로 머리 뒤 바이트를 올리고 이어 읽는다(`header` 와 같은 길 — 올린 바이트에서 바깥 칸도 읽힌다).
         *          - 판이 같은데 배치 해시가 다르면 칸을 바꾸고 판을 올리지 않은 것이다 — 틀리게 읽지 않고 타입 이름과 함께 거절한다.
         *          - 새 판(내리기)이거나 단계가 빠졌으면 거절한다.
         *          칸 형식: 수 · bool · 비트필드 깃발(잇닿은 것을 8 개까지 한 바이트에 묶는다) · 열거(이름이 아닌 값, 열거자 밖은 거절) · `string` · `hashed_string` · float2/3/4 · quaternion · int2 · 반사 구조체(그 구조체의 Transient 가 아닌 칸 전부를
         *          머리 없이 안에 — 구조체 배치는 바깥 타입의 해시에 든다) · 자기 코덱을 낸 값 형식(`findStateValue`) · 이것들의 시퀀스. 그 밖의 형식은 프로세스를 멈춘다(칸을 리플렉션 밖으로 빼고 손 본문에서 `value` 로 싣는다).
         *          읽은 뒤 `PROPERTY( Min · Max )` 를 지키지 않으면 거절한다. 컴포넌트는 `Component::kStateBytesRoot` 를 켠 형식만 받는다(없으면 컴파일이 진다).
         *          그런 컴포넌트는 기반으로 받아 동적 형식이 따로라 보통 `reflectedAs` 를 쓴다(`GameModeComponent::serializeState`).
         */
        template <typename T>
        void reflected( T& inoutObject )
        {
            static_assert( internal::StateTypeUtil::isStateBytesCarried<T>(),
                           "a Component carries its RuntimeState fields through the object state (ObjectStateSerializer); set kStateBytesRoot = true on the base that carries them in state bytes" );
            const TypeInfo& type = requireReflectedType( internal::StateTypeUtil::getTypeFullyQualifiedName<T>() );
            reflectedObject( type, &inoutObject, findReflectedLayoutHash( type ) );
        }
        /**
         * @brief `reflected` 와 같되 칸 목록을 @p dynamicType(@p inoutObject 의 실제 형식 — 기반 참조로 받은 컴포넌트)에서 읽습니다.
         * @details @p dynamicType 이 @p T 이거나 그 파생이 아니면 프로세스를 멈춘다(다른 객체의 칸 자리로 읽지 않는다). 다중 상속을 쓰지 않아 기반 주소가 객체 주소다.
         *          컴포넌트 제약은 `reflected` 와 같다. 표시는 물려받으므로 @p T 에 켜져 있으면 @p dynamicType 에도 켜져 있다.
         */
        template <typename T>
        void reflectedAs( const TypeInfo& dynamicType, T& inoutObject )
        {
            static_assert( internal::StateTypeUtil::isStateBytesCarried<T>(),
                           "a Component carries its RuntimeState fields through the object state (ObjectStateSerializer); set kStateBytesRoot = true on the base that carries them in state bytes" );
            reflectedDerived( dynamicType, internal::StateTypeUtil::getTypeFullyQualifiedName<T>(), &inoutObject );
        }
        /**
         * @brief 상태 칸 형식 @p TField(시퀀스 · C 배열이면 원소)가 낸 상태 코덱(`StateValueFunction`, `ReflectionFwd.h`)입니다. 생성 코드가 `PROPERTY( RuntimeState )` 칸마다 묶습니다(`PropertyInfo::_pStateValue`). 없으면 nullptr 입니다.
         * @details 값 형식은 `serializeState( StateIO& )` 를 두거나(위층 형식, `RTSUnitID`) 이 클래스의 `value` 오버로드를 가진다(Core 의 `Countdown` · `FixedStepTimer` ·
         *          `RateAccumulator` · `DeterministicRandom32` 와 그 파생 `DeterministicRandom32`). 언리얼 `TStructOpsTypeTraits::WithSerializer` 자리다.
         *          REFLECT 값 형식으로 등록하지 않는 까닭: Core 형식은 리플렉션 층 아래라 REFLECT 를 붙일 수 없고, 읽기 검사(NaN · 범위 · 씨앗 0)를 가진 코덱이 이미 있는 형식에
         *          칸 목록을 또 적으면 정본이 둘이 된다. 반사 형식은 코덱이 있어도 안쪽 칸으로 싣는다(`reflected` 의 잎 판정이 먼저다).
         *          내장 표 줄(`ReflectBuiltins.xxx`)의 형식은 코덱을 가질 수 없다. 생성 코드가 묶지 않아서다(`StateIO.cpp` 의 static_assert).
         */
        template <typename TField>
        static constexpr StateValueFunction findStateValue()
        {
            using Leaf = std::remove_all_extents_t<TField>;
            if constexpr ( internal::StateTypeUtil::isStateValue<Leaf>() )
                return &valueErased<Leaf>;
            else if constexpr ( internal::HasValueType<Leaf>::value )
                return findStateValue<typename Leaf::value_type>();
            else
                return nullptr;
        }

        /**
         * @brief 값 형식 코덱 @p pStateValue 로 @p pValue 를 쓴 바이트를 @p outBytes 끝에 붙입니다. 상태 바이트 밖에서 값 형식을 싣는 곳(Snapshot 직렬화 · 상태 해시)이 이것만 쓴다.
         * @details 쓰기는 값을 바꾸지 않는다(`writeObject` 와 같은 약속) — 그래서 const 를 벗겨 넘긴다.
         */
        static void writeStateValue( StateValueFunction pStateValue, const void* pValue, vector<uint8>& outBytes );
        /** @brief `writeStateValue` 가 쓴 바이트(@p pData, @p size)를 끝까지 읽습니다. 코덱이 거절하거나 바이트가 남으면 false 이고, 그때 값은 코덱이 남긴 그대로입니다. */
        [[nodiscard]] static bool readStateValue( StateValueFunction pStateValue, void* pValue, const uint8* pData, size_t size );

        /** @brief `reflected` 머리(타입 판 uint32 + 칸 배치 해시 uint64)의 바이트 수입니다. 바이트를 고쳐 읽는 테스트가 칸 자리를 셀 때 씁니다. */
        static constexpr size_t kReflectedHeaderBytes = sizeof( uint32 ) + sizeof( uint64 );
        /** @brief `reflected` 가 싣는 칸 배치(이름 · 형식 · 순서, 구조체 칸은 안쪽까지)의 해시입니다. `LayoutSerializer::computeSchemaHash` 와 같은 FNV-1a 64 입니다. */
        [[nodiscard]] static uint64 computeReflectedLayoutHash( const TypeInfo& type );
        /**
         * @brief @p type 의 상태 칸 중 `reflected` 가 실을 수 없는 칸(안쪽 구조체 칸 포함)마다 오류(`StateIO.UnsupportedStateField`, 글 `형식::칸 (칸 형식)`)를 @p context 에 적습니다. 멈추지 않습니다.
         * @details 저장하는 순간 멈출 칸을 미리 찾는 검증기다. 결과는 검증 공용 형식(`ValidationContext`)에 적어 테스트 · 개발 도구가 같은 문맥으로 받는다(언리얼 `IsDataValid` 자리).
         *          판정은 배치 해시와 같은 걷기라 두 벌로 갈라지지 않는다. 걷기가 런타임 코드라 배포 구성에서 이 입구만 빼지 않는다. 판정은 상태 바이트로 오는 형식에만 맞다.
         *          컴포넌트의 PROPERTY 는 오브젝트 상태(`ObjectStateSerializer`, 핸들은 저장 id 로 적고 읽은 뒤 되찾는다)가 싣고 상태 해시(`Component::hashCombineState`)가 접는다.
         *          그래서 컴포넌트의 핸들 상태 칸이 여기 걸려도 결함이 아니다(언리얼 SaveGame 칸의 오브젝트 참조가 아카이브 재매핑을 타는 자리). 상태 바이트로 오는 컴포넌트는
         *          `Component::kStateBytesRoot` 를 켠 형식뿐이고(컴파일이 막는다) 형식 정보의 `TypeDescFlag::StateBytesRoot` 로 보인다. 테스트는 컴포넌트가 아닌 형식과
         *          그 표시가 있는 컴포넌트를 본다(`StateIOReflectedTest.EveryRuntimeStateFieldIsCarried` · `GameModeTest.EveryRuntimeStateFieldIsCarried`).
         */
        static void validateStateLayout( const TypeInfo& type, ValidationContext& context );
        /**
         * @brief 칸 배치의 정규 글입니다. `computeReflectedLayoutHash` 가 해시하는 글과 같은 걷기다(칸마다 `이름:형식;`, 시퀀스 `[원소]` · `[fixed 원소]`, 구조체 `{안쪽}`).
         * @details @p bStateRoleOnly 가 참이면 최상위는 상태 칸만(상태 바이트), 거짓이면 Transient 가 아닌 칸 전부다(영속 레코드). 실을 수 없는 칸 · 너무 깊은 구조체는
         *          형식 이름만 남기고 @p context 에 오류로 적는다. 출시 대조의 배치 글(`--write-state-layouts`)이 쓴다.
         */
        [[nodiscard]] static string describeReflectedLayout( const TypeInfo& type, bool bStateRoleOnly, ValidationContext& context );

        /** @brief 형식 안의 형식이지만 읽기가 그 형식만 사본에 받아 끝까지 맞으면 옮깁니다. 바깥이 사본 없는 판(`SW_DECLARE_STATE_IO_IN_PLACE`)일 때 씁니다. */
        template <typename T>
        void valueAtomic( T& inoutValue )
        {
            if ( isWriting() )
            {
                value( inoutValue );
                return;
            }
            T restored = inoutValue;
            value( restored ); // 새 `StateIO` 를 열지 않는다 — 열면 이 형식의 `end()` 가 바깥의 남은 칸을 거절한다
            if ( isOk() )
                inoutValue = std::move( restored );
        }

        /**
         * @brief 설정 · 카탈로그로 초기화한 뒤에 읽는 규칙 객체입니다. 읽을 때 @p initialize( 새 값 ) 으로 초기화한 새 값에 읽어 옮깁니다(다시 읽힌 카탈로그면 그 판에 묶인다).
         * @details 초기화하지 못했거나 읽다 어긋나면 실패를 남기고 @p inoutValue 는 그대로다. 앞서 옮긴 다른 값을 되돌리는 것은 바깥 입구의 몫이다(`readInPlaceOrRevert`).
         * @return 쓰기이거나 읽어 옮겼으면 true 입니다. false 면 바로 나갑니다.
         */
        template <typename T, typename TInitialize>
        [[nodiscard]] bool valueInitialized( T& inoutValue, TInitialize&& initialize )
        {
            if ( isWriting() )
            {
                value( inoutValue );
                return true;
            }
            T initialized;
            if ( validate( initialize( initialized ) ) == false )
                return false;
            value( initialized );
            if ( isOk() == false )
                return false;
            inoutValue = std::move( initialized );
            return true;
        }

        /**
         * @brief `valueInitialized` 와 같되, 기본 생성자가 없는(카탈로그와 함께만 만드는) 규칙 객체를 `optional` 칸으로 싣습니다.
         * @details 쓰기는 칸이 차 있어야 하고(열리지 않은 판은 거절), 읽기는 @p makeValue 가 새로 만든 값에 읽어 끝까지 맞을 때만 칸을 갈아 끼웁니다. 어긋나면 칸은 그대로다.
         * @param makeValue `optional<T>()` — 같은 카탈로그로 새 값을 만든다. 비어 있으면(만들지 못함) 실패다(까닭은 만든 쪽이 오류로 남긴다).
         * @return 쓰기이거나 읽어 옮겼으면 true 입니다. false 면 바로 나갑니다.
         */
        template <typename T, typename TMake>
        [[nodiscard]] bool optionalValue( optional<T>& inoutSlot, TMake&& makeValue )
        {
            if ( isWriting() )
            {
                if ( validateFilled( inoutSlot ) == false )
                    return false;
                value( *inoutSlot );
                return true;
            }
            optional<T> made = makeValue();
            if ( validate( made.has_value() ) == false )
                return false;
            value( *made );
            if ( isOk() == false )
                return false;
            inoutSlot.emplace( std::move( *made ) );
            return true;
        }

        /** @brief 저장 폭이 @p TStored 인 칸입니다(`int32` 칸을 `uint8` 로 놓거나 범위를 보지 않는 열거). 읽은 값의 범위는 부르는 쪽이 봅니다. */
        template <typename TStored, typename T>
        void valueAs( T& inoutValue )
        {
            TStored stored = static_cast<TStored>( inoutValue );
            value( stored );
            if ( isReading() )
                inoutValue = static_cast<T>( stored ); // NOLINT(bugprone-signed-char-misuse): 저장 폭 `int8` 은 글자가 아니라 8 비트 정수다 — 부호 확장이 맞는 변환이다
        }

        /** @brief 저장 폭이 @p TStored 인 열거입니다. `TEnum::Count` 이상을 거절합니다(`BitReader::readEnum` 과 같은 규칙 — 상한을 부르는 쪽이 적지 않는다). */
        template <typename TStored = uint8, typename TEnum>
        void enumValue( TEnum& inoutValue )
        {
            TStored stored = static_cast<TStored>( inoutValue );
            value( stored );
            if ( isReading() && validate( stored < static_cast<TStored>( TEnum::Count ) ) )
                inoutValue = static_cast<TEnum>( stored );
        }

        /** @brief 0 · 1 깃발 하나입니다. 다른 값을 거절합니다. 비트필드는 `SW_STATE_BITFLAG` 를 씁니다. */
        template <typename T>
        void flag( T& inoutFlag )
        {
            value( inoutFlag );
            validate( static_cast<uint8>( inoutFlag ) <= SW_TRUE );
        }

        /** @brief 고정된 값(형식 판, 설정이 정한 개수)입니다. 읽을 때 같지 않으면 거절합니다. */
        template <typename T>
        void expect( const T& expected )
        {
            T stored = expected;
            value( stored );
            validate( stored == expected );
        }

        /**
         * @brief 형식 @p format 의 머리(표 · 판)입니다. 읽을 때 표가 다르면 거절합니다.
         * @details 읽은 판이 옛것이면 형식이 든 단계(`StateFormatDesc`)로 머리 뒤 바이트를 올린 뒤 이어 읽습니다.
         *          단계가 실패하거나 새 판(내리기)이면 오류를 남기고 거절합니다(옛 판을 그대로 읽는 폴백은 없다). 올린 바이트는 이 입구가 들고,
         *          그 뒤의 칸(바깥 형식의 남은 칸 포함 — 단계가 그대로 옮긴다)은 거기서 읽힌다. 언리얼 `FCustomVersion` 의 판 분기를 순수 함수 사슬로 둔 자리다.
         *          표가 다르면 판을 알 수 없다는 경고(`StateIO.HeaderTagMismatch`)를 남기고 거절합니다 — 표가 있어 첫 판(0)과 판 칸이 없는 바이트가 갈린다.
         */
        void header( const StateFormatDesc& format );

        /**
         * @brief 읽는 중이고 @p bCondition 이 거짓이면 거절합니다. 지금까지 맞으면 true 입니다. 쓰는 중에는 늘 true 입니다.
         * @details 헤더에 둔다. 정적 분석기가 "읽는 중 거짓이면 false" 를 보아야 `io.validate( p != nullptr )` 뒤의 역참조를 널로 보지 않는다.
         */
        bool validate( bool bCondition )
        {
            if ( isReading() && bCondition == false )
                _pArchive->setError();
            return isOk();
        }
        /**
         * @brief 칸 @p slot 이 차 있으면 true 입니다. 비었으면 읽기와 쓰기 모두 거절하고(`fail`) false 입니다.
         * @details `validate` 는 쓰는 중에 늘 통과하므로(쓰는 값은 믿는다) 빈 `optional` 칸을 쓰려는 길을 못 막는다. 열리기 전 상태를 쓰면 호출 순서의 결함이라 거절로 끝낸다.
         */
        template <typename T>
        [[nodiscard]] bool validateFilled( const optional<T>& slot )
        {
            if ( slot.has_value() == false )
                fail();
            return slot.has_value();
        }
        /**
         * @brief 읽을 때 남은 바이트가 없어야 합니다. 상태 하나가 아카이브 하나를 차지하는 형식이 끝에 부릅니다.
         * @details 다른 상태의 칸(`value`)으로 읽히는 중이면 보지 않습니다. 남은 바이트는 바깥 형식의 뒤 칸이고 검사는 바깥의 `end()` 몫입니다.
         */
        void end() { validate( _nestedDepth != 0 || _pArchive->getRemainingBytes() == 0 ); }
        /** @brief 지금 읽기 · 쓰기를 실패로 남깁니다. */
        void fail() { _pArchive->setError(); }
        /** @brief 읽은 이름 @p name 이 선언 표에 없다고 알리고(`StateIO.UndeclaredName`) 읽기를 거절합니다(`declaredName`). */
        void rejectUndeclaredName( const hashed_string& name );

        /** @brief 개수 하나입니다. 읽을 때 원소마다 적어도 @p minBytesPerElement 바이트라 남은 바이트로 담을 수 없는 개수를 거절합니다. @p inoutCount 는 쓸 값을 넣어 부릅니다. */
        void serializeCount( uint32 minBytesPerElement, uint32& inoutCount );
        /**
         * @brief 목록의 개수입니다. 쓸 때는 @p writtenCount(목록 크기)를 uint32 로 좁혀 쓰고, 담기지 않으면 쓰지 않고 실패로 남깁니다. 읽을 때는 `serializeCount` 와 같이 거릅니다.
         * @return 쓴 · 읽은 개수입니다. 실패면 0 입니다.
         */
        [[nodiscard]] uint32 listCount( uint32 minBytesPerElement, size_t writtenCount );

        /**
         * @brief 개수 + 원소들입니다. 읽을 때 목록을 비우고 기본값 원소를 하나 더할 때마다 @p element 를 부릅니다. 거절되면 그 자리에서 멈춥니다.
         * @details 원소는 읽는 만큼만 만든다(`reflected` 의 목록과 같다) — 개수를 먼저 믿고 다 만들면 위조된 개수 하나가 남은 바이트 ÷ @p minBytesPerElement × 원소 크기만큼 메모리를 잡는다.
         *          @p element 안에서 @p inoutList 를 바꾸지 않는다(지금 원소까지만 들어 있다).
         */
        template <typename T, typename TElement>
        void list( vector<T>& inoutList, uint32 minBytesPerElement, TElement&& element )
        {
            const uint32 elementCount = listCount( minBytesPerElement, inoutList.size() );
            if ( isOk() == false )
                return;
            if ( isReading() )
                inoutList.clear();
            for ( uint32 index = 0; index < elementCount && isOk(); ++index )
            {
                if ( isReading() )
                    inoutList.emplace_back();
                element( inoutList[index] );
            }
        }
        /**
         * @brief `list` 와 같되 원소 하나의 최소 바이트를 손으로 적지 않고 `measureElementBytes` 로 셉니다. @p element 는 `( StateIO& entryIO, T& )` 를 받습니다.
         * @details 칸을 더하고 손으로 센 크기를 고치지 않으면 개수 거르기가 칸 배치와 어긋난다. 크기는 칸 배치 하나에서 나온다.
         *          기본값 원소가 가장 짧은 꼴이어야 한다(고정 칸, 빈 글 · 빈 목록은 길이 칸만). 기본값일 때 칸이 더 붙는 원소는 3 인자 `list` 로 최소 크기를 적는다.
         */
        template <typename T, typename TElement>
        void list( vector<T>& inoutList, TElement&& element )
        {
            list( inoutList, measureElementBytes<T>( element ), [this, &element]( T& entry )
            { element( *this, entry ); } );
        }
        /** @brief 기본값 원소 하나를 @p element( `StateIO&`, `T&` ) 로 써 본 바이트 수입니다. 개수를 머리에 따로 둔 형식(`FractureAsset`)도 이것으로 개수를 거른다. */
        template <typename T, typename TElement>
        [[nodiscard]] static uint32 measureElementBytes( TElement&& element )
        {
            Archive archive;
            T       entry{};
            {
                StateIO entryIO( archive );
                element( entryIO, entry );
            }
            return static_cast<uint32>( archive.getSize() );
        }
        /** @brief 정수 · 이름 같은 값의 목록입니다. */
        template <typename T>
        void list( vector<T>& inoutList )
        {
            constexpr bool bLengthPrefixed = std::is_same_v<T, hashed_string> || std::is_same_v<T, string> || std::is_same_v<T, TagID> || std::is_same_v<T, FlagName>;
            list( inoutList, static_cast<uint32>( bLengthPrefixed ? sizeof( uint32 ) : sizeof( T ) ), [this]( T& entry )
            { value( entry ); } );
        }

        /** @brief 이름 목록입니다. 읽을 때 하나씩 @p isValid( id ) 로 보고 뒤에 붙이므로, @p isValid 는 지금까지 붙은 목록(겹침, 앞 목록과의 관계)을 볼 수 있습니다. */
        template <typename TValid>
        void nameList( vector<hashed_string>& inoutList, TValid&& isValid )
        {
            const uint32 nameCount = listCount( sizeof( uint32 ), inoutList.size() );
            if ( isOk() == false )
                return;
            if ( isReading() )
            {
                inoutList.clear();
                inoutList.reserve( nameCount );
            }
            for ( uint32 index = 0; index < nameCount; ++index )
            {
                hashed_string id = isWriting() ? inoutList[index] : hashed_string{};
                value( id );
                if ( isReading() )
                {
                    if ( isOk() == false || validate( isValid( id ) ) == false )
                        return;
                    inoutList.push_back( id );
                }
            }
        }

        /** @brief 정의 포인터 ↔ id 입니다. 없으면 빈 이름으로 놓입니다. 읽을 때 @p find( id ) 가 찾지 못하면 거절합니다. */
        template <typename TDef, typename TFind>
        void reference( const TDef*& pInOutDef, TFind&& find )
        {
            hashed_string id = pInOutDef != nullptr ? pInOutDef->_id : hashed_string{};
            value( id );
            if ( isReading() )
            {
                pInOutDef = id.empty() ? nullptr : find( id );
                validate( id.empty() || pInOutDef != nullptr );
            }
        }

        /**
         * @brief 표와 판, 길이가 붙은 본문 구간 하나입니다. 자리가 정해진 구간에 씁니다. 본문이 아니라 표나 판이 다르면 거절합니다.
         * @details 쓸 때는 @p body 를 새 아카이브에 받아 길이를 붙이고, 읽을 때는 구간을 잘라 @p body 에 넘긴다. 본문 안의 거절은 바깥 아카이브에 옮겨진다.
         */
        template <typename TBody>
        void section( const StateFormatDesc& format, TBody&& body )
        {
            if ( isReading() )
            {
                Archive sectionBody;
                if ( readExpectedSection( *_pArchive, format, sectionBody ) == false )
                {
                    fail();
                    return;
                }
                sectionBody.setObjectIDRemap( _pSourceArchive->getObjectIDRemap() ); // 구간 본문은 새 아카이브라 표를 물려준다
                bool bBodyRead = false;
                {
                    StateIO bodyIO( sectionBody );
                    body( bodyIO );
                    bBodyRead = bodyIO.isOk();
                } // 판을 올려 읽었으면 남은 바이트가 이때 본문에 돌아온다
                validate( bBodyRead && sectionBody.isOk() && sectionBody.getRemainingBytes() == 0 );
                return;
            }
            Archive sectionBody;
            sectionBody.setObjectIDRecord( _pSourceArchive->getObjectIDRecord() );
            StateIO bodyIO( sectionBody );
            body( bodyIO );
            writeSection( *_pArchive, format, sectionBody );
        }

        /** @brief @p object 의 `serializeState` 로 씁니다. `serializeState` 는 쓸 때 값을 바꾸지 않으므로 const 를 벗겨도 안전합니다(언리얼 `Serialize` 도 const 가 아닌 함수 하나다). */
        template <typename T>
        static void writeObject( const T& object, Archive& outArchive )
        {
            StateIO io( outArchive );
            const_cast<T&>( object ).serializeState( io );
        }
        /**
         * @brief @p object 를 바이트 묶음 하나로 씁니다(세이브 몫 · 시뮬레이션 상태처럼 상태 하나가 바이트 하나를 차지하는 입구). 짝은 `readBytes` 다.
         * @details 쓰기 아카이브가 오류면(길이 한도를 넘음) @p outBytes 를 비우고 false 를 돌려준다 — 반쪽 바이트를 내지 않는다.
         *          빈 바이트와 실패를 가르는 것은 반환값이다(상태가 없어 0 바이트인 성공과 한도를 넘은 실패가 같은 모양이 되지 않는다).
         */
        template <typename T>
        [[nodiscard]] static bool writeBytes( const T& object, vector<uint8>& outBytes, vector<uint64>* pObjectIDRecord = nullptr )
        {
            Archive archive;
            archive.setObjectIDRecord( pObjectIDRecord ); // 실은 오브젝트 id 를 모은다(셀 상태 뜨기)
            writeObject( object, archive );
            if ( archive.isOk() == false )
            {
                outBytes.clear();
                return false;
            }
            archive.writeData( outBytes );
            return true;
        }
        /** @brief `writeBytes` 가 쓴 바이트를 빈 값에서 읽습니다. @p pData 가 없거나 끝까지 맞지 않으면 false 이고 @p outObject 는 빈 값입니다(로그는 부르는 쪽이 남긴다). */
        template <typename T>
        [[nodiscard]] static bool readBytes( const uint8* pData, const size_t size, T& outObject )
        {
            outObject = T{};
            if ( pData == nullptr )
                return false;
            Archive archive( pData, size );
            return readAtomic( outObject, archive );
        }
        /** @brief 사본에 읽고 끝까지 맞으면 옮깁니다. 실패하면 @p object 는 그대로입니다. */
        template <typename T>
        [[nodiscard]] static bool readAtomic( T& object, Archive& archive )
        {
            T       restored = object;
            StateIO io( archive );
            restored.serializeState( io );
            if ( io.isOk() == false )
                return false;
            object = std::move( restored );
            return true;
        }
        /** @brief @p object 에 바로 읽습니다. 원자성은 그 형식의 `serializeState` 가 스스로 지킵니다. */
        template <typename T>
        [[nodiscard]] static bool readInPlace( T& object, Archive& archive )
        {
            StateIO io( archive );
            object.serializeState( io );
            return io.isOk();
        }
        /**
         * @brief @p object 에 바로 읽고, 끝까지 맞지 않으면 읽기 전 상태의 바이트로 되돌립니다. 되돌리지도 못하면 오류를 남깁니다.
         * @details 사본을 만들 수 없고(추상 기반) 본문이 칸마다 멤버에 바로 읽는 컴포넌트가 씁니다(`SW_DECLARE_STATE_IO_OR_REVERT`). 형식마다 되돌림을 적지 않는다.
         *          오류에 적을 이름은 @p object 의 `getTypeName` 이다(리플렉션 생성 헤더를 끌어오지 않는다).
         */
        template <typename T>
        [[nodiscard]] static bool readInPlaceOrRevert( T& object, Archive& archive )
        {
            Archive previous;
            writeObject( object, previous );
            if ( readInPlace( object, archive ) )
                return true;
            previous.setReadModeAndResetPosition( true );
            if ( readInPlace( object, previous ) == false )
                reportNotReverted( object.getTypeName().c_str() );
            return false;
        }

        // 아래는 바이트 약속의 낮은 층이다. `serializeState` 는 위의 칸 함수를 쓰고, 이것은 입구 자신과 일부러 꾸민 바이트를 만드는 테스트, 섹션을 표로 갈라 읽는 쪽이 쓴다.
        /**
         * @brief 구간 하나를 씁니다. 표, 버전, 본문 길이(uint32), 본문 순입니다. 읽는 쪽은 모르는 표를 길이로 건너뜁니다.
         * @details 상태 하나에 키트와 기반 상태 여럿을 실을 때 쓴다(키트 여럿을 든 디렉터).
         *          한 구간의 형식이 바뀌어도 다른 구간은 그대로 읽히고, 빠진 구간은 읽는 쪽이 새 판으로 둔다.
         *          @p body 는 쓰기 모드로 다 쓴 아카이브이다.
         */
        static void writeSection( Archive& outArchive, const StateFormatDesc& format, const Archive& body );
        /**
         * @brief `writeSection` 이 쓴 구간 하나의 머리를 읽고 본문을 자릅니다. 본문은 읽기 전용 보기이며 @p archive 의 바이트를 가리킵니다.
         * @return 머리가 잘렸거나 길이가 남은 바이트를 넘으면 없음이며, @p archive 에 오류를 남긴다. 값으로 돌려줘 실패한 읽기가 부르는 쪽의 칸을 덮지 않는다.
         */
        [[nodiscard]] static optional<Section> readSection( Archive& archive );
        /**
         * @brief 형식 @p format 의 구간 하나를 읽어 본문을 @p outBody 로 자릅니다. 다른 표이거나 올릴 수 없는 판이면 false 입니다.
         * @details 자리가 정해진 구간(디렉터가 든 키트 상태)은 이것으로 읽는다 — 표와 버전을 부르는 쪽이 따로 견주면 하나를 빼먹는다(버전을 안 봐 옛 판을 새 판으로 읽었다).
         *          옛 판 구간은 `upgradeSectionBody` 로 올린 본문(@p outBody 가 소유)을 돌려준다.
         */
        [[nodiscard]] static bool readExpectedSection( Archive& archive, const StateFormatDesc& format, Archive& outBody );
        /**
         * @brief 형식 @p format 의 판 @p fromVersion 구간 본문 @p inoutBody 를 지금 판까지 올립니다(`header` 와 같은 단계). 같은 판이면 그대로 true 입니다.
         * @details 올리면 @p inoutBody 는 올린 바이트를 소유한 읽기 아카이브가 된다. 새 판이거나 단계가 실패하면 오류를 남기고 false 이며 @p inoutBody 는 그대로다.
         *          구간에 실린 상태의 단계는 구간 머리 뒤 바이트(그 상태가 쓴 바이트 전부 — 안쪽 머리가 있으면 그것까지)를 받는다.
         */
        [[nodiscard]] static bool upgradeSectionBody( const StateFormatDesc& format, uint32 fromVersion, Archive& inoutBody );

        static void               writeName( Archive& outArchive, const hashed_string& name );
        [[nodiscard]] static bool readName( Archive& archive, hashed_string& outName );

        /** @brief `reflected` 가 @p T 의 칸 앞에 놓는 머리(타입 판 + 칸 배치 해시)를 씁니다. 리플렉션 상태 칸을 든 형식의 바이트를 일부러 꾸미는 테스트가 씁니다. */
        template <typename T>
        static void writeReflectedHeader( Archive& outArchive )
        {
            const TypeInfo& type = requireReflectedType( internal::StateTypeUtil::getTypeFullyQualifiedName<T>() );
            writeReflectedHeader( type, findReflectedLayoutHash( type ), outArchive );
        }
        /** @brief 타입 정보로 머리를 씁니다. `reflected` 의 쓰기도 이것을 부른다 — 머리 모양이 한 곳에서 나온다. */
        static void writeReflectedHeader( const TypeInfo& type, uint64 layoutHash, Archive& outArchive );

        static void writeInt2( Archive& outArchive, const int2& value );
        static void readInt2( Archive& archive, int2& outValue );

        static void               writeRandom( Archive& outArchive, const DeterministicRandom32& random );
        [[nodiscard]] static bool readRandom( Archive& archive, DeterministicRandom32& outRandom );

        static void               writeStepTimer( Archive& outArchive, const FixedStepTimer& timer );
        [[nodiscard]] static bool readStepTimer( Archive& archive, FixedStepTimer& inoutTimer );

        static void               writeCountdown( Archive& outArchive, const Countdown& countdown );
        [[nodiscard]] static bool readCountdown( Archive& archive, Countdown& outCountdown );
        static void               writeRateAccumulator( Archive& outArchive, const RateAccumulator& accumulator );
        [[nodiscard]] static bool readRateAccumulator( Archive& archive, RateAccumulator& outAccumulator );

    private:
        /**
         * @brief @p type 의 칸 배치 해시를 타입마다 한 번 셈해 둔 값입니다 — 롤백 · 스냅숏 프레임 경로가 호출마다 칸 배치 글을 짜지 않게 한다.
         * @details 타입 표 세대(`TypeRegistry::getGeneration`)가 오르면(핫 리로드 · 모듈 해제) 다시 센다. 캐시는 스레드마다라 잠그지 않는다(롤백 워커가 함께 부른다).
         *          캐시를 머리의 템플릿에 두지 않는다 — DLL 로 내보낸 클래스의 인라인 함수는 thread_local 정적 지역을 가질 수 없다(MSVC C2492).
         */
        [[nodiscard]] static uint64 findReflectedLayoutHash( const TypeInfo& type );
        /** @brief 이름이 @p fullyQualifiedName 인 등록된 타입입니다. 없으면(리플렉션 생성이 빠짐) 프로세스를 멈춥니다 — 대체 형식으로 읽지 않는다. */
        static const TypeInfo& requireReflectedType( const hashed_string& fullyQualifiedName );
        /** @brief `readInPlaceOrRevert` 가 읽기 전 상태로도 돌아가지 못했음을 알립니다. 로그를 머리에 끌어오지 않게 템플릿 밖에 둔다. */
        static void reportNotReverted( const utf8* pTypeName );
        /** @brief `reflected` 의 본문입니다(머리 + 칸). @p layoutHash 는 부르는 쪽이 셈해 둔 `computeReflectedLayoutHash( type )` 입니다(`findReflectedLayoutHash`). */
        void reflectedObject( const TypeInfo& type, void* pObject, uint64 layoutHash );
        /** @brief `reflectedAs` 의 본문입니다. @p dynamicType 이 @p staticFullyQualifiedName 이거나 그 파생인지 본 뒤 `reflectedObject` 로 넘깁니다. */
        void reflectedDerived( const TypeInfo& dynamicType, const hashed_string& staticFullyQualifiedName, void* pObject );
        /** @brief 칸만(머리 없이) 씁니다 · 읽습니다. @p bStateRoleOnly 면 `RuntimeState` 칸만(최상위), 아니면 Transient 가 아닌 칸 전부(안쪽 구조체)입니다. */
        void reflectedProperties( const TypeInfo& type, void* pObject, bool bStateRoleOnly, uint32 depth );

        template <typename T>
        static void valueErased( StateIOBase& io, void* pValue )
        {
            static_cast<StateIO&>( io ).value( *static_cast<T*>( pValue ) );
        }

        /** @brief 난수 상태입니다. 0 은 있을 수 없는 상태라 거절합니다. */
        void valueRandom( DeterministicRandom32& inoutRandom );

        /** @brief 아카이브에서 나머지 바이트를 모두 읽어 @p outBytes 에 담습니다(남은 것이 없으면 빈다). */
        static void readRemainingBytes( Archive& archive, vector<uint8>& outBytes );
        /** @brief @p bytes 를 제 버퍼로 옮겨 처음부터 읽는 아카이브입니다(판을 올린 본문). */
        [[nodiscard]] static Archive makeOwnedReadArchive( const vector<uint8>& bytes );
        /** @brief 판을 올린 @p bytes 를 이 입구가 소유하고 거기서 이어 읽습니다(`header` · `reflectedObject`). */
        void continueFromBytes( const vector<uint8>& bytes );

    private:
        Archive*            _pArchive;         ///< 지금 읽고 쓰는 아카이브 — 처음엔 받은 것, 판을 올리면 `_pUpgradedArchive`
        Archive*            _pSourceArchive;   ///< 받은 아카이브(빌림)
        unique_ptr<Archive> _pUpgradedArchive; ///< `header` 가 올린 바이트(올리지 않았으면 nullptr)
        uint32              _nestedDepth;      ///< `value` 로 안쪽 상태를 읽고 쓰는 겹 수
        uint8               _bReading : 1;
    };
} // namespace sw

// 세 공개 선언이 함께 펼치는 몸통이다. `readState` 가 부르는 읽기 함수(`StateIO::readAtomic` · `readInPlace` · `readInPlaceOrRevert`)만 다르다.
#define SW_DECLARE_STATE_IO_INTERNAL( readFunction )          \
    void writeState( ::sw::Archive& outArchive ) const        \
    {                                                         \
        ::sw::StateIO::writeObject( *this, outArchive );      \
    }                                                         \
    [[nodiscard]] bool readState( ::sw::Archive& archive )    \
    {                                                         \
        return ::sw::StateIO::readFunction( *this, archive ); \
    }                                                         \
    void serializeState( ::sw::StateIO& io )

/**
 * @def SW_DECLARE_STATE_IO
 * @brief 클래스 안에 `serializeState` 선언과 호출부가 부르는 `writeState` · `readState` 를 둡니다. `readState` 는 사본에 읽고 끝까지 맞으면 옮깁니다(복사 · 이동 대입이 되어야 합니다).
 * @details 호출부(`ComponentStateCodec`, 테스트, 다른 형식)는 이름을 그대로 부르고, 본문은 `serializeState` 하나뿐이다.
 */
#define SW_DECLARE_STATE_IO() SW_DECLARE_STATE_IO_INTERNAL( readAtomic )

/**
 * @def SW_DECLARE_STATE_IO_IN_PLACE
 * @brief `SW_DECLARE_STATE_IO` 의 사본 없는 판입니다. 사본을 만들 수 없는 형식(참조 칸, 컴포넌트)과 사본 비용이 문제인 경로만 씁니다. `serializeState` 가 지역 변수에 읽어 끝까지 맞으면 대입합니다.
 */
#define SW_DECLARE_STATE_IO_IN_PLACE() SW_DECLARE_STATE_IO_INTERNAL( readInPlace )

/**
 * @def SW_DECLARE_STATE_IO_OR_REVERT
 * @brief `SW_DECLARE_STATE_IO_IN_PLACE` 와 같되 `readState` 가 거절하면 읽기 전 상태로 되돌립니다(`StateIO::readInPlaceOrRevert`). 본문이 칸마다 멤버에 바로 읽어 지역 사본을 두지 못하는 형식만 씁니다.
 */
#define SW_DECLARE_STATE_IO_OR_REVERT() SW_DECLARE_STATE_IO_INTERNAL( readInPlaceOrRevert )

/**
 * @def SW_DECLARE_REFLECTED_STATE_IO
 * @brief `SW_DECLARE_STATE_IO` 에 본문까지 둡니다 — `serializeState` 가 리플렉션 상태 칸(`PROPERTY( RuntimeState )`)만 싣습니다(`StateIO::reflected`).
 *        리플렉션 밖 값이나 칸 사이 검사를 더할 형식은 `SW_DECLARE_STATE_IO` 를 두고 본문 첫 줄에 `io.reflected( *this );` 를 부른다.
 */
#define SW_DECLARE_REFLECTED_STATE_IO() \
    SW_DECLARE_STATE_IO()               \
    {                                   \
        io.reflected( *this );          \
    }

/** @brief 비트필드 깃발 하나입니다(`uint8 _b<이름> : 1` 은 참조로 받을 수 없다). 0 · 1 밖을 거절합니다. */
#define SW_STATE_BITFLAG( io, field )                      \
    do                                                     \
    {                                                      \
        ::uint8 stateFlag = static_cast<::uint8>( field ); \
        ( io ).flag( stateFlag );                          \
        if ( ( io ).isReading() )                          \
        {                                                  \
            ( field ) = stateFlag;                         \
        }                                                  \
    } while ( false )
