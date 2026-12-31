/**
 * @file ReflectedValue.h
 * @brief 리플렉션 호출 · 이벤트가 주고받는 "타입 이름이 붙은 값" 하나와, 인자 타입마다 값을 바꾸는 표입니다.
 * @details `TaskValue` 는 담긴 타입을 모릅니다(크기만 압니다). 이름으로 함수를 부르는 쪽(콘솔 명령 · 비주얼 스크립팅 · 기믹 배선)은
 *          인자의 C++ 타입을 모르고 값을 넘기므로, 값에 타입 이름을 붙이고(`ReflectedValue`) 인자 자리마다 그 이름을 보고 바꿉니다
 *          (`ReflectTypeOps::_pConvert`). 같은 타입이면 그대로, 숫자끼리는 형 변환, 글이면 그 타입으로 읽습니다.
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/CoreFwd.h"
#include "Core/CoreMinimal.h"
#include "Core/Math/PackedValues.h"
#include "Core/ReflectionSchema/ReflectBuiltinTraits.h"
#include "Core/Task/TaskArgs.h"
#include "Core/Time/TimePointFwd.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct EnumInfo;
    struct float2;
    struct float3;
    struct float4;
    struct float4x4;
    struct quaternion;
    struct SRGBColor; // Color.h — 내장 표(ReflectBuiltins.xxx)가 이름만 본다
    struct TagID;

    class SlotHandle;
    class TypeRegistry;

    /**
     * @brief 내장 타입의 표 안 자리입니다. 순서는 `ReflectBuiltins.xxx` 의 줄 순서입니다.
     * @details 범위 있는 열거형이라 정수 · -1 감시값과 섞이지 않는다 — "내장 타입이 아님" 은 `kNone`(표 밖, `kCount` 뒤)이다.
     *          줄 이름(`kint8` · `kbool` …)이 정규 이름에 `k` 를 붙인 것이라(`bool` 은 키워드) 없음도 같은 모양 `kNone` 으로 둔다.
     */
    enum class ReflectBuiltinIndex : uint8
    {
#define SW_REFLECT_BUILTIN_TYPE( CanonicalName, ... ) k##CanonicalName,
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
        kCount,
        kNone, ///< 내장 타입이 아니다(열거형 · 구조체)
    };

    /** @brief 내장 타입 줄마다의 모양 · 역할 표입니다. 순서는 `ReflectBuiltinIndex` 입니다. */
    REFLECT( DevReflect )
    struct SW_API ReflectBuiltinTraitTable
    {
        REFLECT_BODY( DevReflect );
        // Roles 칸 철자(`Interp|State`)를 그대로 식으로 읽게 하는 열거자 별칭입니다.
        static constexpr ReflectBuiltinRole None   = ReflectBuiltinRole::None;
        static constexpr ReflectBuiltinRole Interp = ReflectBuiltinRole::Interp;
        static constexpr ReflectBuiltinRole State  = ReflectBuiltinRole::State;

        static constexpr ReflectBuiltinTraits kArrTraits[] = {
#define SW_REFLECT_BUILTIN_TYPE( CanonicalName, CppType, TextConv, Ns, Widget, Layout, Members, Roles, ... ) { ReflectBuiltinLayoutSpelling::Layout, Roles },
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
        };
        static_assert( sizeof( kArrTraits ) / sizeof( kArrTraits[0] ) == static_cast<size_t>( ReflectBuiltinIndex::kCount ), "kArrTraits must have one row per ReflectBuiltins.xxx type" );

        /**
         * @brief State 줄이 실릴 길이 있는지입니다 — num · f32 · i32 · angle 은 Layout 으로, none 은 손 처리기로(모양마다의 길은 `ReflectBuiltinTraits::getStateForm`). State 가 아닌 줄은 참이다.
         *        `ReflectedValue.cpp` 가 줄마다 `static_assert` 로 본다.
         */
        static constexpr bool isStateCarried( const ReflectBuiltinIndex builtinIndex )
        {
            const ReflectBuiltinTraits traits = get( builtinIndex );
            if ( traits.hasRole( State ) == false )
                return true;
            return traits.hasStateComponents() || ( traits.getStateForm() == ReflectBuiltinStateForm::Hand && hasStateHandHandler( builtinIndex ) );
        }

        /** @brief @p builtinIndex 의 모양 · 역할입니다. 표 밖(`kNone`)이면 모양 None · 역할 없음입니다. */
        static constexpr ReflectBuiltinTraits get( const ReflectBuiltinIndex builtinIndex )
        {
            return builtinIndex < ReflectBuiltinIndex::kCount ? kArrTraits[static_cast<size_t>( builtinIndex )] : ReflectBuiltinTraits{ ReflectBuiltinLayout::None, None };
        }

    private:
        /**
         * @brief Layout 이 none 인 State 줄 가운데 상태 직렬화 · 상태 해시가 손으로 싣는 줄입니다. 목록은 여기 하나다 — `StateIO::reflected` · `Component::hashCombineState` ·
         *        테스트의 값 바꾸기가 이 줄마다 손 처리기를 둔다.
         */
        FUNCTION( TestCallable )
        static constexpr bool hasStateHandHandler( const ReflectBuiltinIndex builtinIndex )
        {
            return builtinIndex == ReflectBuiltinIndex::kbool || builtinIndex == ReflectBuiltinIndex::kstring || builtinIndex == ReflectBuiltinIndex::khashed_string ||
                   builtinIndex == ReflectBuiltinIndex::kDuration || builtinIndex == ReflectBuiltinIndex::kTagID;
        }
    };

    /** @brief C++ 타입 T 의 내장 타입 자리입니다. 내장 타입이 아니면 `ReflectBuiltinIndex::kNone` 입니다. */
    template <typename T>
    struct ReflectBuiltinOf
    {
        static constexpr ReflectBuiltinIndex kIndex = ReflectBuiltinIndex::kNone;
    };

#define SW_REFLECT_BUILTIN_TYPE( CanonicalName, CppType, ... )                               \
    template <>                                                                              \
    struct ReflectBuiltinOf<CppType>                                                         \
    {                                                                                        \
        static constexpr ReflectBuiltinIndex kIndex = ReflectBuiltinIndex::k##CanonicalName; \
    };
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE

    struct ReflectedValue;

    /**
     * @brief 내장 타입이 값 하나로 어떻게 읽히는지의 갈래입니다. 숫자 · 글 · 불리언을 가르는 곳(스키마 이주 · UI 바인딩)이 타입 이름 목록 대신 이것만 봅니다.
     * @details 갈래는 타입에서 한 곳(아래 `ReflectBuiltinInfo::getReflectBuiltinType`)이 정한다 — 표에 줄을 더하면 갈래가 따라오고, 압축 타입은 성분이 하나일 때만 Number 다.
     *          UI 바인딩 값(`UIBindingValue::_type`)도 이 갈래를 쓴다. 리플렉션 열거다(바인딩 오류 글이 이름을 낸다).
     *          갈래를 더하면 열거자와 갈래마다의 줄(`UIBindingValue.cpp` 의 `kArrTypeOp` — 빠지면 컴파일이 멈춘다)을 더한다.
     */
    ENUM()
    enum class ReflectBuiltinType : uint8
    {
        None,   ///< 값이 없다(UI 바인딩의 빈 값). 내장 타입 표는 이 갈래를 내지 않는다(표 밖 자리는 Other)
        Bool,   ///< bool
        Number, ///< 정수 · 실수 · 성분이 하나인 압축 타입(half · unorm · snorm)
        Text,   ///< string · hashed_string
        Other,  ///< 그 밖(벡터 · 쿼터니언 · 행렬 · 핸들 · 성분이 여럿인 압축 타입 · atomic)
        Count,  ///< 끝 표식(갈래 수, `kEnumCount`). 값으로 쓰지 않는다
    };

    /** @brief 내장 타입 자리(`ReflectBuiltinIndex`) 하나를 묻는 정적 함수 모음입니다. 몸통은 `ReflectedValue.cpp` 에 있습니다. */
    struct ReflectBuiltinInfo
    {
        /** @brief 내장 타입 자리의 갈래입니다(`ReflectBuiltinType`). 표 밖 자리(`kNone`)는 Other 입니다. */
        SW_API static ReflectBuiltinType getBuiltinType( ReflectBuiltinIndex builtinIndex );
        /**
         * @brief 내장 타입 자리의 성분 수입니다 — Layout 이 f32 · i32 면 멤버 수, num · angle 이면 1, none 이거나 표 밖이면 0 입니다.
         * @details 멤버 수가 타입 크기와 맞는지는 `ReflectedValue.cpp` 가 컴파일 때 본다.
         */
        SW_API static uint8 getBuiltinComponentCount( ReflectBuiltinIndex builtinIndex );
        /** @brief 내장 타입 자리가 정수형(`std::is_integral`, bool 포함)이면 true 입니다. num 칸을 실수와 정수로 가르는 곳(UI 애니메이션)이 씁니다. 표 밖이면 false 입니다. */
        SW_API static bool isBuiltinInteger( ReflectBuiltinIndex builtinIndex );
        /** @brief 내장 타입 자리의 정규 이름(`int32` · `string` · `float3` …)입니다. */
        SW_API static const hashed_string& getBuiltinTypeName( ReflectBuiltinIndex builtinIndex );
        /**
         * @brief 갈래가 Number 인 내장 타입 값 하나(@p pValue)를 float64 로 읽습니다 — 정수 · 실수 · 성분이 하나인 압축 타입.
         * @details 타입 이름 목록을 따로 두지 않는다 — 읽는 길은 `ReflectBuiltins.xxx` 줄마다 하나씩 만들어지고, 표에 줄을 더하면 따라온다.
         *          무한대 · NaN 도 그대로 돌려준다(범위 검사가 밖이라고 판정하게).
         * @return 범위 밖 자리이거나 Number 갈래가 아니면 false(@p outValue 는 그대로)
         */
        [[nodiscard]] SW_API static bool readNumber( ReflectBuiltinIndex builtinIndex, const void* pValue, float64& outValue );
        /**
         * @brief 정수 · bool 내장 타입 값 하나(@p pValue)를 int64 로 읽습니다. uint64 는 비트 그대로 int64 로 바꿉니다(2^63 이상은 음수).
         * @return 범위 밖 자리이거나 정수 · bool 이 아니면(실수 · 압축 타입 포함) false(@p outValue 는 그대로)
         */
        [[nodiscard]] SW_API static bool readInteger( ReflectBuiltinIndex builtinIndex, const void* pValue, int64& outValue );
        /**
         * @brief 갈래가 Number 인 내장 타입 값 하나(@p pValue)에 @p value 를 씁니다. 정수 타입은 가장 가까운 정수로 반올림합니다.
         * @return 범위 밖 자리 · Number 갈래가 아님 · 그 타입이 담지 못하는 값(정수 · 압축 타입 범위 밖, float32 를 넘는 유한값)이면 false(@p pValue 는 그대로)
         */
        [[nodiscard]] SW_API static bool writeNumber( ReflectBuiltinIndex builtinIndex, void* pValue, float64 value );
        /**
         * @brief `writeNumber` 와 같되, 그 타입이 담지 못하는 유한값을 거절하지 않고 끝 값으로 잘라 씁니다(UI 바인딩 · 슬라이더처럼 바깥 값이 범위를 넘을 수 있는 쓰기).
         * @return 범위 밖 자리 · Number 갈래가 아님 · NaN · 무한대면 false(@p pValue 는 그대로)
         */
        [[nodiscard]] SW_API static bool writeNumberClamped( ReflectBuiltinIndex builtinIndex, void* pValue, float64 value );
        /** @brief 내장 타입 값 하나(@p pValue)를 사람이 읽는 글로 씁니다(`ReflectedValue::toText` 와 같은 서식). 범위 밖 자리는 빈 글입니다. */
        SW_API static string formatBuiltin( ReflectBuiltinIndex builtinIndex, const void* pValue );
        /**
         * @brief @p in 을 @p builtinIndex 내장 타입의 값으로 바꿉니다 — 숫자끼리 형 변환, 글은 읽기, 숫자는 글로.
         * @return 바꿀 수 없으면 false(@p outValue 는 그대로)
         */
        [[nodiscard]] SW_API static bool convertToBuiltin( const ReflectedValue& in, ReflectBuiltinIndex builtinIndex, TaskValue& outValue );
        /**
         * @brief 정규 이름이나 별칭(`int` · `sw::string`)의 내장 타입 자리입니다. 별칭은 @p registry 로 정규 이름으로 바꿔 찾습니다. 내장 타입이 아니면 `ReflectBuiltinIndex::kNone` 입니다.
         *        표를 훑으므로 이름밖에 없을 때(기록 타입)만 쓴다 — 칸은 `PropertyInfo::resolveValueTypes`, 함수 인자는 `ReflectTypeOps::_builtinIndex` 가 이미 안다.
         * @details `ReflectBuiltinOf<T>::kIndex` 와 같은 형식이라 `findBuiltinIndex( name, registry ) == ReflectBuiltinOf<string>::kIndex` 로 바로 견준다.
         */
        [[nodiscard]] SW_API static ReflectBuiltinIndex findBuiltinIndex( const hashed_string& typeName, const TypeRegistry& registry );
        /** @brief 정규 이름(`getReflectTypeName` 이 준 것 — `ReflectedValue::_typeName`)의 내장 타입 자리입니다. 별칭은 풀지 않아 `kNone` 입니다. */
        [[nodiscard]] SW_API static ReflectBuiltinIndex findCanonicalBuiltinIndex( const hashed_string& typeName );

        /**
         * @brief 타입 T 의 정규 이름입니다. 같은 T 는 어디서 물어도 같은 이름입니다.
         * @details 내장 타입은 표의 이름(`int32`), 나머지(열거형 · 구조체)는 컴파일러가 알려 주는 정규 이름(`sw::DamageEvent`)입니다.
         *          `ReflectedValue::make<T>` 와 인자 변환이 이 이름 하나로 "같은 타입인가" 를 답합니다.
         */
        template <typename T>
        static hashed_string getReflectTypeName()
        {
            if constexpr ( ReflectBuiltinOf<T>::kIndex != ReflectBuiltinIndex::kNone )
                return ReflectBuiltinInfo::getBuiltinTypeName( ReflectBuiltinOf<T>::kIndex );
            else
                return ReflectTypeName::typeFullyQualifiedName<T>();
        }

        /**
         * @brief State 줄의 값 하나(@p pValue)를 성분마다 @p visitComponent( 성분& ) 에 넘깁니다. num 은 그 산술 타입 하나, f32 · angle · i32 는 float32 · int32 를 성분 수만큼입니다.
         * @details 싣는 길(`ReflectBuiltinStateForm`)로 가르는 곳은 여기 하나다 — 상태 직렬화 · 상태 해시 · 그 테스트가 함께 쓴다.
         * @return 성분으로 싣는 줄이 아니면(손 처리기 줄 · State 아님 · 표 밖) 부르지 않고 false 입니다.
         */
        template <typename TVoid, typename TVisitor>
        static bool visitStateComponents( const ReflectBuiltinIndex builtinIndex, TVoid* pValue, TVisitor&& visitComponent )
        {
            static_assert( std::is_void_v<TVoid>, "pass the address of the value as void* or const void*" );
            const ReflectBuiltinTraits traits = ReflectBuiltinTraitTable::get( builtinIndex );
            if ( traits.hasStateComponents() == false )
                return false;
            switch ( traits.getStateForm() )
            {
                case ReflectBuiltinStateForm::Number:
                {
                    using NumberVisitor                                = void ( * )( TVoid*, std::remove_reference_t<TVisitor>& );
                    static constexpr NumberVisitor kArrNumberVisitor[] = {
#define SW_REFLECT_BUILTIN_TYPE( CanonicalName, CppType, ... ) pickStateNumberVisitor<CppType, ReflectBuiltinTraitTable::get( ReflectBuiltinIndex::k##CanonicalName ).isStateNumber(), TVoid, std::remove_reference_t<TVisitor>>(),
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
                    };
                    kArrNumberVisitor[static_cast<size_t>( builtinIndex )]( pValue, visitComponent );
                    return true;
                }
                case ReflectBuiltinStateForm::Float32s:
                {
                    visitStateArray<float32>( pValue, getBuiltinComponentCount( builtinIndex ), visitComponent );
                    return true;
                }
                case ReflectBuiltinStateForm::Int32s:
                {
                    visitStateArray<int32>( pValue, getBuiltinComponentCount( builtinIndex ), visitComponent );
                    return true;
                }
                case ReflectBuiltinStateForm::NotCarried:
                case ReflectBuiltinStateForm::Hand:
                {
                    break;
                }
            }
            return false;
        }

        /**
         * @brief @p T 의 갈래입니다. 새 갈래의 타입은 여기에 분기를 더한다(분기가 없으면 Other 라 숫자로 읽히지 않는다).
         * @details 상수 식이라 표를 짓는 곳(`if constexpr`)이 쓴다. 런타임 질의는 `ReflectBuiltinInfo::getBuiltinType` 가 같은 값을 돌려줍니다.
         */
        template <typename T>
        static constexpr ReflectBuiltinType getReflectBuiltinType()
        {
            if constexpr ( std::is_same_v<T, bool> )
                return ReflectBuiltinType::Bool;
            else if constexpr ( std::is_integral_v<T> || std::is_floating_point_v<T> )
                return ReflectBuiltinType::Number;
            else if constexpr ( std::is_same_v<T, string> || std::is_same_v<T, hashed_string> )
                return ReflectBuiltinType::Text;
            else if constexpr ( kIsPackedValue<T> )
                return PackedValueTraits<T>::kComponentCount == 1 ? ReflectBuiltinType::Number : ReflectBuiltinType::Other;
            else
                return ReflectBuiltinType::Other;
        }

    private:
        /** @brief @p TVoid 가 const 면 const @p T 입니다(`visitStateComponents` 가 읽기 · 쓰기에 같이 쓴다). */
        template <typename TVoid, typename T>
        using StateComponent = std::conditional_t<std::is_const_v<TVoid>, const T, T>;

        template <typename T, typename TVoid, typename TVisitor>
        static void visitStateArray( TVoid* pValue, const uint8 componentCount, TVisitor& visitComponent )
        {
            StateComponent<TVoid, T>* const pComponent = static_cast<StateComponent<TVoid, T>*>( pValue );
            for ( uint8 index = 0; index < componentCount; ++index )
            {
                visitComponent( pComponent[index] );
            }
        }

        template <typename T, typename TVoid, typename TVisitor>
        static void visitStateNumber( TVoid* pValue, TVisitor& visitComponent )
        {
            visitComponent( *static_cast<StateComponent<TVoid, T>*>( pValue ) );
        }

        /** @brief State 역할인 num 줄이면 그 타입의 걷기, 아니면 nullptr 입니다. 산술이 아닌 타입은 걷기를 인스턴스화하지 않는다. */
        template <typename T, bool bNumber, typename TVoid, typename TVisitor>
        static constexpr auto pickStateNumberVisitor() -> void ( * )( TVoid*, TVisitor& )
        {
            if constexpr ( bNumber )
                return &visitStateNumber<T, TVoid, TVisitor>;
            else
                return nullptr;
        }
    };

    /**
     * @brief 타입 이름이 붙은 값 하나입니다. 리플렉션 호출의 인자 · 반환, 이벤트의 인자로 오갑니다.
     * @details 값은 그 타입의 `TaskValue` 입니다(인자 하나를 꺼낼 때 생성 호출기가 `args.get<T>` 로 그대로 읽는 꼴). 이름이 비면
     *          "값 없음" 이고, 인자 자리에 넘기면 그 인자 타입의 기본값이 됩니다.
     */
    struct SW_API ReflectedValue
    {
        hashed_string _typeName; ///< 담긴 값의 정규 타입 이름(`ReflectBuiltinInfo::getReflectTypeName<T>`). 비면 값이 없다
        TaskValue     _value;

        ReflectedValue() = default;
        ReflectedValue( const hashed_string& typeName, TaskValue value );

        /** @brief T 의 값을 담습니다. */
        template <typename T>
        static ReflectedValue make( T value )
        {
            using Stored = std::decay_t<T>;
            if constexpr ( std::is_same_v<Stored, string_view> )
                return makeText( value ); // 뷰는 담지 않는다 — 받는 쪽이 부른 뒤에 읽어도 글이 남게 복사한다(`ReflectTypeOpsOf<string_view>`)
            else
                return ReflectedValue( ReflectBuiltinInfo::getReflectTypeName<Stored>(), TaskValue{ Stored( std::move( value ) ) } );
        }

        /** @brief 글을 담습니다(`string`). 인자 자리에서 그 타입으로 읽힙니다 — 콘솔 명령 · 기본 인자가 이 길입니다. */
        static ReflectedValue makeText( string_view text );

        /** @brief 값이 없으면 true 입니다. */
        bool isEmpty() const { return _typeName.empty() || _value.hasValue() == false; }

        /** @brief 담긴 값이 T 면 그 자리, 아니면 nullptr 입니다. 바꾸지 않습니다(바꿔 읽으려면 `ReflectTypeOps::_pConvert`). */
        template <typename T>
        const T* findValue() const
        {
            if ( _value.hasValue() == false || _typeName != ReflectBuiltinInfo::getReflectTypeName<T>() )
                return nullptr;
            return _value.getPointer<T>();
        }

        /** @brief 담긴 값이 등록된 열거형이면 그 정보, 아니면 nullptr 입니다. */
        const EnumInfo* findStoredEnum() const;

        /** @brief 사람이 읽는 글입니다. 내장 타입 · 열거형 · 값 형식(`REFLECT( Value )`)만 값이 보이고 나머지는 `<타입 이름>` 입니다. */
        string toText() const;
        /**
         * @brief 주소 @p pValue 의 값(정규 이름 @p typeName)을 `toText` 와 같은 규칙으로 글로 바꿉니다. 값을 담지 않고 주소만 아는 자리(개발 화면의 칸 걷기)가 쓴다.
         * @param pEnumInfo 그 이름의 등록된 열거형. 열거형이 아니면 nullptr
         */
        static string formatText( const hashed_string& typeName, const EnumInfo* pEnumInfo, const void* pValue );

        /**
         * @brief 담긴 값을 열거형 @p enumTypeName 의 값으로 읽습니다 — 같은 열거형 · 정수(알려진 값만) · 이름 글.
         * @return 읽지 못하면 false
         */
        [[nodiscard]] bool readEnumValue( const hashed_string& enumTypeName, int64& outValue ) const;
    };

    /** @brief 타입 하나의 이름 · 갈래와 값 변환입니다. 함수 인자 · 반환 · 이벤트 인자의 자리마다 하나를 가리킵니다. */
    struct ReflectTypeOps
    {
        /** @brief 정규 이름(`ReflectBuiltinInfo::getReflectTypeName<T>`)입니다. */
        hashed_string ( *_pGetTypeName )();
        /**
         * @brief @p in 을 이 타입의 값으로 바꿔 @p outValue 에 씁니다. 같은 타입이면 그대로, 아니면 바꿀 수 있을 때만(내장 타입 · 열거형).
         *        빈 @p in 은 이 타입의 기본값입니다.
         * @return 바꿀 수 없으면 false
         */
        bool ( *_pConvert )( const ReflectedValue& in, TaskValue& outValue );
        /** @brief 내장 타입이면 표 안 자리입니다(아니면 `kNone`). 컴파일 때 정해져 부를 때마다 이름으로 찾지 않는다(언리얼 `FProperty` 가 형식을 스스로 아는 자리). */
        ReflectBuiltinIndex _builtinIndex;
        uint8               _bEnum : 1; ///< C++ 열거형입니다. 등록(`ENUM()`)했는지는 `TypeRegistry` 가 안다
    };

    /** @brief T 의 `ReflectTypeOps` 입니다. 생성 코드가 인자 타입마다 `&ReflectTypeOpsOf<T>::kOps` 를 적습니다. */
    template <typename T>
    struct ReflectTypeOpsOf
    {
        [[nodiscard]] static bool convert( const ReflectedValue& in, TaskValue& outValue )
        {
            if ( in.isEmpty() )
            {
                if constexpr ( std::is_default_constructible_v<T> )
                {
                    outValue = TaskValue{ T{} };
                    return true;
                }
                else
                {
                    return false;
                }
            }
            if ( in._typeName == ReflectBuiltinInfo::getReflectTypeName<T>() )
            {
                outValue = in._value;
                return true;
            }
            if constexpr ( ReflectBuiltinOf<T>::kIndex != ReflectBuiltinIndex::kNone )
            {
                return ReflectBuiltinInfo::convertToBuiltin( in, ReflectBuiltinOf<T>::kIndex, outValue );
            }
            else if constexpr ( std::is_enum_v<T> )
            {
                int64 raw{ 0 };
                if ( in.readEnumValue( ReflectBuiltinInfo::getReflectTypeName<T>(), raw ) == false )
                    return false;
                outValue = TaskValue{ static_cast<T>( raw ) };
                return true;
            }
            else
            {
                return false;
            }
        }

        /** @brief `convert` 가 성공해 담은 값을 인자로 꺼냅니다(이벤트 broadcast). */
        static const T& read( const TaskValue& value ) { return *value.getPointer<T>(); }

        static constexpr ReflectTypeOps kOps{ &ReflectBuiltinInfo::getReflectTypeName<T>, &convert, ReflectBuiltinOf<T>::kIndex, std::is_enum_v<T> ? SW_TRUE : SW_FALSE };
    };

    /**
     * @brief `string_view` 인자는 `string` 으로 바꿔 `TaskArgs` 에 담고, 호출기는 그 글을 가리키는 뷰를 넘깁니다(`read`). 뷰는 호출이 끝날 때까지 산다.
     * @details 언리얼 UFUNCTION 은 FStringView 인자를 받지 않아 FString 복사를 요구한다. 여기서는 런타임 API 가 이미 `string_view` 를 받으므로 래퍼 함수 없이 반사한다.
     *          반환 형식 `string_view` 는 가리킬 글이 호출과 함께 사라지므로 생성기가 오류로 막는다(`MemberCollector::collectMethod`).
     */
    template <>
    struct ReflectTypeOpsOf<string_view> : ReflectTypeOpsOf<string>
    {
        /** @brief `convert` 가 담은 글을 가리킵니다. 비었으면 빈 뷰입니다. */
        static string_view read( const TaskValue& value )
        {
            const string* const pText = value.getPointer<string>();
            return pText != nullptr ? string_view( *pText ) : string_view{};
        }
    };
} // namespace sw
