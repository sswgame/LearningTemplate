/**
 * @file PropertyGridBuiltinValue.h
 * @brief 내장 값 타입(`ReflectBuiltins.xxx`)과 엔진 값 형식(`PropertyGridValueTypes`)마다 인스펙터 위젯 종류와 CallInEditor 인자를 정하는 테이블입니다.
 * @details ImGui 에 의존하지 않으므로 테스트를 붙일 수 있다. 테이블의 항목은 `ReflectBuiltins.xxx` 를 include 해서 만들므로, 내장 타입이
 *          하나 늘어나면 그 줄의 Widget 칸으로 `PropertyGridWidgetFor` 특수화가 만들어진다. 엔진 값 형식은 `PropertyGridValueTypes` 에 이름 하나를
 *          더하면 내장 줄 뒤에 줄이 이어진다. 그리는 쪽은 `PropertyDrawerSubsystem.cpp` 이다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/PackedValues.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Task/TaskArgs.h"

#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct float2;
    struct float3;
    struct float4;
    struct float4x4;
    struct FunctionInfo;
    struct quaternion;
    struct TagID;

    class ComponentHandle;
    class GameObjectHandle;
    class SlotHandle;
} // namespace sw

namespace sw::editor
{
    /** @brief 인스펙터가 내장 값 타입 하나를 그리는 위젯 종류입니다. 프로퍼티와 CallInEditor 인자가 같은 종류를 씁니다. */
    ENUM()
    enum class PropertyGridValueWidget : uint8
    {
        None,      ///< 위젯이 없다. 내장 타입에는 없어야 한다
        Number,    ///< 정수와 실수 드래그. 범위, 슬라이더, 단위 메타를 지원한다
        Checkbox,  ///< bool 과 reflected_atomic<bool>
        Text,      ///< string. 애셋 경로 메타가 있으면 드롭 대상이 된다
        Name,      ///< hashed_string. Enter 로 확정하며 키 입력마다 인턴하지 않는다
        Vector2,   ///< float2
        Vector3,   ///< float3. 색 메타가 있으면 색 선택기를 쓴다
        Vector4,   ///< float4. 색 메타가 있으면 색 선택기를 쓴다
        Matrix,    ///< float4x4. 행 네 개로 그린다
        Rotation,  ///< quaternion. 오일러 각(도)으로 보여 준다
        Handle,    ///< SlotHandle, ComponentHandle, GameObjectHandle. id 정수로 보여 준다
        Tag,       ///< TagID. 속성 칸 · CallInEditor 인자 모두 선언 표 콤보(`DeclaredNameCombo`)로 고른다
        Packed,    ///< 저장 전용 압축 타입(half, unorm, snorm, RGB10A2 …). `PackedValueTraits` 의 성분 실수로 편집하고 `fromFloats` 로 다시 담는다. 값은 양자화 한 칸 안에서 되돌려진다
        Direction, ///< OctahedralNormal. 방향 xyz 로 편집하고 바뀐 때만 다시 인코딩한다(저장된 좌표 u, v 를 매 프레임 다시 담지 않는다)
        Duration,  ///< Duration. 프로퍼티는 칸 단위(…Ms 면 밀리초)의 수로 드래그하고 범위 · 슬라이더 메타를 따른다. 칸 이름이 없는 CallInEditor 인자는 초로 드래그한다
        TimePoint, ///< 시각(`UnixMilliseconds` 등). 틱 수 정수로 드래그한다(단위는 형식이 든다)
    };

    template <PropertyGridValueWidget Widget>
    struct PropertyGridWidgetType
    {
        static constexpr PropertyGridValueWidget kWidget = Widget;
    };

    /** @brief 형식 목록입니다. 표를 짓는 쪽이 `TValue...` 를 풀어 줄을 만든다. */
    template <typename... TValue>
    struct PropertyGridTypeList
    {
        template <typename T>
        static constexpr bool kContains = std::disjunction_v<std::is_same<T, TValue>...>;
    };

    /** @brief 핸들 위젯으로 그리는 엔진 값 형식(`REFLECT( Value )`)입니다. 테이블 · 인자 위젯 · 위젯 등록이 내장 줄 뒤에 이 차례로 잇는다. */
    using PropertyGridValueTypes = PropertyGridTypeList<ComponentHandle, GameObjectHandle>;

    /**
     * @brief 값 타입 하나의 위젯 종류입니다.
     * @details 내장 타입의 특수화는 `ReflectBuiltins.xxx` 의 Widget 칸에서 만든다(아래). 표에도 `PropertyGridValueTypes` 에도 없는 타입은 컴파일되지 않는다.
     */
    template <typename T>
    struct PropertyGridWidgetFor : PropertyGridWidgetType<PropertyGridValueWidget::Handle>
    {
        static_assert( PropertyGridValueTypes::kContains<T>, "PropertyGridWidgetFor: not a builtin row and not listed in PropertyGridValueTypes" );
    };

    // 위젯 종류는 `ReflectBuiltins.xxx` 의 Widget 칸이 정본이다 — 줄을 더하면 특수화가 따라오고, 칸 철자가 열거자에 없으면 컴파일이 멈춘다.
#define SW_REFLECT_BUILTIN_TYPE( CanonicalName, CppType, TextConv, Ns, Widget, ... )                \
    template <>                                                                                     \
    struct PropertyGridWidgetFor<CppType> : PropertyGridWidgetType<PropertyGridValueWidget::Widget> \
    {                                                                                               \
    };
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE

    struct PropertyGridMethodArgumentSlot;

    /** @brief 값 타입 하나의 테이블 항목입니다. 항목 순서는 `ReflectBuiltins.xxx`, `PropertyGridValueTypes` 의 순서입니다. */
    struct PropertyGridBuiltinValue
    {
        const utf8* _pTypeName;                    ///< 파서가 칸과 인자에 적는 이름(`int32` · `GameObjectHandle`). 이름공간이 없다
        hashed_string ( *_pGetReflectTypeName )(); ///< 값(`ReflectedValue`)의 정규 이름(`ReflectBuiltinInfo::getReflectTypeName`). 엔진 값 형식은 이름공간이 붙는다
        /** @brief 그 C++ 타입의 기본값입니다. CallInEditor 인자 입력란의 첫 값이며, 생성된 호출기가 `args.get<T>` 로 그대로 꺼냅니다. */
        TaskValue ( *_pMakeDefault )();
        /** @brief 그 C++ 타입 값(@p pValue)을 문자열로 만듭니다. 반환값 표시와 읽기 전용 프로퍼티가 함께 씁니다. */
        void ( *_pFormatValue )( const void* pValue, utf8* pOutBuffer, uint32 capacity );
        /** @brief TaskValue 에 들어 있는 그 C++ 타입 값의 주소를 반환합니다. 비어 있으면 nullptr 입니다. */
        const void* ( *_pFindTaskValue )( const TaskValue& value );
        /** @brief 그 C++ 타입 값(@p pValue)의 사본을 TaskValue 로 만듭니다. 프로퍼티 그리드의 값 행(`PropertyValueRow::_value`)이 위젯에 넘기는 값입니다. */
        TaskValue ( *_pReadValue )( const void* pValue );
        /** @brief TaskValue @p value 에 든 그 C++ 타입 값을 @p pValue 에 씁니다. 비었거나 크기가 그 타입과 다르면 false 이고 쓰지 않습니다. */
        bool ( *_pWriteValue )( const TaskValue& value, void* pValue );
        PropertyGridValueWidget _widget; ///< 프로퍼티와 인자를 그리는 위젯 종류
        uint8                   _index;  ///< 테이블 안의 인덱스

        // 내장 값 타입 테이블을 읽어 CallInEditor 의 인자 판정과 인자 묶기를 한 테이블로 처리합니다.
        /** @brief 인스펙터가 CallInEditor 인자 입력란을 그리는 최대 개수입니다. 넘는 메서드는 호출할 수 없습니다. */
        static constexpr uint32 kMaxMethodArgumentCount = 8;
        /** @brief `ReflectBuiltins.xxx` 의 내장 타입 수입니다. 테이블은 이 줄들 뒤에 `PropertyGridValueTypes` 의 줄을 잇는다. */
        static constexpr uint32 kBuiltinCount = 0
// 줄마다 `+1` 을 이어 붙여 센다(`0 +1 +1 …`).
#define SW_REFLECT_BUILTIN_TYPE( ... ) +1
#include "Core/ReflectionSchema/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
            ;

        /** @brief @p index 번째 항목을 반환합니다. */
        static const PropertyGridBuiltinValue& getBuiltin( uint32 index );
        /** @brief 파서가 적은 이름(`PropertyInfo::_typeName`)으로 항목을 찾습니다. 테이블에 없는 타입이면 nullptr 입니다. */
        static const PropertyGridBuiltinValue* findBuiltin( string_view typeName );

        /**
         * @brief @p method 의 인자 입력란을 맞춥니다. 입력란 수를 인자 수에 맞추고, 타입이 바뀐 입력란은 기본값으로 되돌립니다.
         * @return 모든 인자를 인스펙터가 채울 수 있으면 true 입니다. 인자가 `kMaxMethodArgumentCount` 를 넘거나 테이블에 없는 타입의 인자가 있으면 false 입니다.
         */
        [[nodiscard]] static bool prepareMethodArgs( const FunctionInfo& method, vector<PropertyGridMethodArgumentSlot>& inoutListSlot );
        /**
         * @brief 인자 입력란들을 호출 인자(`ReflectedValue` — 칸의 정규 타입 이름 + 값)로 묶습니다. `ReflectionInvoke::call` 이 인자 자리마다 바꿔 넣고,
         *        바꿀 수 없으면 `ArgumentMismatch` 로 부르지 않습니다(호출기에 C++ 타입이 다른 값을 넘기는 길이 없다).
         */
        static vector<ReflectedValue> makeMethodArgs( const vector<PropertyGridMethodArgumentSlot>& listSlot );
    };

    /** @brief CallInEditor 인자 입력란 하나입니다. 값은 항상 `_builtinIndex` 항목의 C++ 타입입니다. */
    struct PropertyGridMethodArgumentSlot
    {
        TaskValue _value;
        uint8     _builtinIndex{ 0 };
    };
} // namespace sw::editor
