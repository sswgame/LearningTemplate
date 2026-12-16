#include "pch.h"

#include "Editor/Common/Widgets/PropertyGrid/Model/PropertyGridBuiltinValue.h"

#include "Core/Base/Duration.h"
#include "Core/Container/SlotHandle.h"
#include "Core/Container/unordered_map.h"
#include "Core/Math/Color.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/PackedValues.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/formatString.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Object/ComponentHandle.h"
#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw::editor
{
    namespace
    {
        struct PropertyGridBuiltinValueInternal
        {
            template <typename T>
            static TaskValue makeDefault()
            {
                return TaskValue{ T{} };
            }

            template <typename T>
            static const void* findTaskValue( const TaskValue& value )
            {
                return value.getPointer<T>();
            }

            template <typename T>
            static TaskValue readValue( const void* pValue )
            {
                return TaskValue{ T( *static_cast<const T*>( pValue ) ) };
            }

            template <typename T>
            static bool writeValue( const TaskValue& value, void* pValue )
            {
                // TaskValue 는 담긴 타입 이름을 들지 않는다 — 크기로만 가린다(값 행은 같은 표 줄의 `_pReadValue` 가 만들었다).
                if ( value.getStoredSize() != sizeof( T ) )
                    return false;
                const T* pSource = value.getPointer<T>();
                if ( pSource == nullptr )
                    return false;
                *static_cast<T*>( pValue ) = *pSource;
                return true;
            }

            /** @brief 내장 타입 값 하나를 글로 씁니다. 타입이 늘었는데 여기 분기가 없으면 컴파일되지 않습니다. */
            template <typename T>
            static void formatValue( const void* pValue, utf8* pOutBuffer, uint32 capacity )
            {
                const T& value = *static_cast<const T*>( pValue );
                if constexpr ( std::is_same_v<T, bool> )
                {
                    formatTruncated( pOutBuffer, capacity, "%#", value ? "true" : "false" );
                }
                else if constexpr ( std::is_same_v<T, reflected_atomic<bool>> )
                {
                    formatTruncated( pOutBuffer, capacity, "%#", value.load( std::memory_order_relaxed ) ? "true" : "false" );
                }
                else if constexpr ( std::is_arithmetic_v<T> )
                {
                    formatTruncated( pOutBuffer, capacity, "%#", value );
                }
                else if constexpr ( std::is_same_v<T, string> || std::is_same_v<T, hashed_string> )
                {
                    formatTruncated( pOutBuffer, capacity, "%#", value.c_str() );
                }
                else if constexpr ( std::is_same_v<T, float2> )
                {
                    formatTruncated( pOutBuffer, capacity, "(%#, %#)", value._x, value._y );
                }
                else if constexpr ( std::is_same_v<T, float3> )
                {
                    formatTruncated( pOutBuffer, capacity, "(%#, %#, %#)", value._x, value._y, value._z );
                }
                else if constexpr ( std::is_same_v<T, float4> || std::is_same_v<T, quaternion> )
                {
                    formatTruncated( pOutBuffer, capacity, "(%#, %#, %#, %#)", value._x, value._y, value._z, value._w );
                }
                else if constexpr ( std::is_same_v<T, float4x4> )
                {
                    formatTruncated( pOutBuffer, capacity, "[(%#, %#, %#, %#), (%#, %#, %#, %#), (%#, %#, %#, %#), (%#, %#, %#, %#)]",
                                     value._11, value._12, value._13, value._14, value._21, value._22, value._23, value._24,
                                     value._31, value._32, value._33, value._34, value._41, value._42, value._43, value._44 );
                }
                else if constexpr ( std::is_same_v<T, SlotHandle> )
                {
                    formatTruncated( pOutBuffer, capacity, "index %# / generation %#", value.index(), value.generation() );
                }
                else if constexpr ( std::is_same_v<T, ComponentHandle> )
                {
                    formatTruncated( pOutBuffer, capacity, "object %# / component %#", value.objectID(), value.componentID() );
                }
                else if constexpr ( std::is_same_v<T, GameObjectHandle> )
                {
                    formatTruncated( pOutBuffer, capacity, "object %#", value.objectID() );
                }
                else if constexpr ( std::is_same_v<T, TagID> )
                {
                    formatTruncated( pOutBuffer, capacity, "%#", value.isValid() ? value.getString() : "(none)" );
                }
                else if constexpr ( std::is_same_v<T, Duration> )
                {
                    formatTruncated( pOutBuffer, capacity, "%# s", value.toSeconds() ); // 편집 위젯(`Duration`)과 같은 초
                }
                else if constexpr ( kIsTimePoint<T> )
                {
                    formatTruncated( pOutBuffer, capacity, "%#", value.count() ); // 편집 위젯(`TimePoint`)과 같은 틱 수
                }
                else if constexpr ( std::is_same_v<T, OctahedralNormal> )
                {
                    // 편집 위젯(`Direction`)과 같은 방향으로 보여 준다. 글 직렬화가 쓰는 저장 좌표 (u, v) 는 `ReflectedValue` 의 글이다.
                    const float3 direction = value.toNormal();
                    formatTruncated( pOutBuffer, capacity, "(%#, %#, %#)", direction._x, direction._y, direction._z );
                }
                else if constexpr ( kIsPackedValue<T> )
                {
                    const PackedFloats floats = PackedValueTraits<T>::toFloats( value );
                    if constexpr ( PackedValueTraits<T>::kComponentCount == 1 )
                        formatTruncated( pOutBuffer, capacity, "%#", floats._arrValue[0] );
                    else if constexpr ( PackedValueTraits<T>::kComponentCount == 2 )
                        formatTruncated( pOutBuffer, capacity, "(%#, %#)", floats._arrValue[0], floats._arrValue[1] );
                    else if constexpr ( PackedValueTraits<T>::kComponentCount == 3 )
                        formatTruncated( pOutBuffer, capacity, "(%#, %#, %#)", floats._arrValue[0], floats._arrValue[1], floats._arrValue[2] );
                    else
                        formatTruncated( pOutBuffer, capacity, "(%#, %#, %#, %#)", floats._arrValue[0], floats._arrValue[1], floats._arrValue[2], floats._arrValue[3] );
                }
                else
                {
                    static_assert( sizeof( T ) == 0, "PropertyGridBuiltinValue: no text format for this builtin type" );
                }
            }

            template <typename T>
            static PropertyGridBuiltinValue makeRow( const utf8* pTypeName )
            {
                PropertyGridBuiltinValue row{};
                row._pTypeName      = pTypeName;
                row._pMakeDefault   = &makeDefault<T>;
                row._pFormatValue   = &formatValue<T>;
                row._pFindTaskValue = &findTaskValue<T>;
                row._pReadValue     = &readValue<T>;
                row._pWriteValue    = &writeValue<T>;
                row._widget         = PropertyGridWidgetFor<T>::kWidget;
                row._index          = 0;
                return row;
            }

            /** @brief `ReflectBuiltins.xxx` 의 내장 타입마다 한 줄입니다. */
            static vector<PropertyGridBuiltinValue> makeTable()
            {
                vector<PropertyGridBuiltinValue> listRow{
#define SW_REFLECT_BUILTIN_TYPE( Canon, CppType, TextConv, Ns, ... ) makeRow<CppType>( #Canon ),
#include "Foundation/Reflection/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
                };
                for ( size_t index = 0; index < listRow.size(); ++index )
                {
                    listRow[index]._index = static_cast<uint8>( index );
                }
                return listRow;
            }

            static const vector<PropertyGridBuiltinValue>& getTable()
            {
                static const vector<PropertyGridBuiltinValue> s_listRow = makeTable();
                return s_listRow;
            }

            /** @brief 형식 이름 → 표 자리입니다. 값 행 · 편집 요청마다 찾으므로 줄을 하나씩 견주지 않는다. 글은 표의 리터럴을 가리킨다. */
            static const unordered_map<string_view, uint32>& getIndexByName()
            {
                static const unordered_map<string_view, uint32> s_mapIndex = []
                {
                    const vector<PropertyGridBuiltinValue>& listRow = getTable();
                    unordered_map<string_view, uint32>      mapIndex;
                    mapIndex.reserve( listRow.size() );
                    for ( uint32 index = 0; index < static_cast<uint32>( listRow.size() ); ++index )
                    {
                        mapIndex.emplace( string_view{ listRow[index]._pTypeName }, index );
                    }
                    return mapIndex;
                }();
                return s_mapIndex;
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{

    const PropertyGridBuiltinValue& PropertyGridBuiltinValue::getBuiltin( uint32 index )
    {
        const vector<PropertyGridBuiltinValue>& listRow = PropertyGridBuiltinValueInternal::getTable();
        SW_ASSERT( index < listRow.size() );
        return listRow[index];
    }

    const PropertyGridBuiltinValue* PropertyGridBuiltinValue::findBuiltin( string_view typeName )
    {
        const unordered_map<string_view, uint32>& mapIndex = PropertyGridBuiltinValueInternal::getIndexByName();
        const auto                                itFound  = mapIndex.find( typeName );
        return itFound != mapIndex.end() ? &PropertyGridBuiltinValueInternal::getTable()[itFound->second] : nullptr;
    }

    bool PropertyGridBuiltinValue::prepareMethodArgs( const FunctionInfo& method, vector<PropertyGridMethodArgumentSlot>& inoutListSlot )
    {
        const size_t paramCount = method._listParameter.size();
        bool         bAllFilled = paramCount <= kMaxMethodArgumentCount;
        inoutListSlot.resize( paramCount < kMaxMethodArgumentCount ? paramCount : kMaxMethodArgumentCount );
        for ( size_t paramIndex = 0; paramIndex < inoutListSlot.size(); ++paramIndex )
        {
            PropertyGridMethodArgumentSlot& slot = inoutListSlot[paramIndex];
            const PropertyGridBuiltinValue* pRow = findBuiltin( method._listParameter[paramIndex]._typeName );
            if ( pRow == nullptr )
            {
                slot._value.reset();
                bAllFilled = false;
                continue;
            }
            const bool bTypeMatches = slot._value.hasValue() && slot._builtinIndex == pRow->_index;
            if ( bTypeMatches == false )
            {
                slot._value        = pRow->_pMakeDefault();
                slot._builtinIndex = pRow->_index;
            }
        }
        return bAllFilled;
    }

    vector<ReflectedValue> PropertyGridBuiltinValue::makeMethodArgs( const vector<PropertyGridMethodArgumentSlot>& listSlot )
    {
        vector<ReflectedValue> listArgument;
        listArgument.reserve( listSlot.size() );
        for ( const PropertyGridMethodArgumentSlot& slot : listSlot )
        {
            listArgument.emplace_back( hashed_string( getBuiltin( slot._builtinIndex )._pTypeName ), slot._value );
        }
        return listArgument;
    }
} // namespace sw::editor
