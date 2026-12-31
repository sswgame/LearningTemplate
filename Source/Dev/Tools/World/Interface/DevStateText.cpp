#include "pch.h"

#include "Dev/Tools/World/Interface/DevStateText.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"

#include "Foundation/Reflection/DevValueType.h"
#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    SW_TEST_GLOBAL_VARIABLE( int32, gv_devStateMaxLines, 64, "object.dump · 인스펙터 Dev State 가 칸 하나에 쓰는 줄 수 상한 (넘으면 끊었다고 적는다)" );

    namespace
    {
        /** @brief 값 하나를 글로 걷습니다. 단계마다 줄을 하나 이상 쓰므로 줄 상한이 재귀 깊이도 막는다. */
        class DevStateTextWriter
        {
        public:
            explicit DevStateTextWriter( const uint32 lineLimit )
                : _text{}
                , _lineLimit{ lineLimit }
                , _lineCount{ 0 }
            {
            }

            string&& takeText() { return std::move( _text ); }

            /** @brief 칸 @p prop 의 값을 지금 줄에 쓰고, 담은 값은 깊이 @p depth 의 줄로 잇습니다. */
            void writeProperty( const PropertyInfo& prop, const void* pInstance, const uint32 depth, const bool bDevProperty )
            {
                if ( prop._pDevValueType != nullptr )
                {
                    writeValue( *prop._pDevValueType, prop.getRawPointer( pInstance ), depth );
                }
                else if ( bDevProperty && prop._bIsBitField == SW_FALSE )
                {
                    // 읽을 묶음이 없는 형식(포인터 · 잠금 · 원자)이다. 형식 이름만 보인다.
                    _text += "<";
                    _text += prop._typeName.c_str();
                    _text += ">";
                }
                else
                {
                    _text += PropertySerializer::formatPropertyText( prop, ObjectAddress{ pInstance }, SerializeContext::getDefault( SerializePurpose::Snapshot ) );
                }
            }

        private:
            /** @brief `DevValueType::_pVisitElements` 가 도는 동안의 자리입니다. */
            struct ElementCursor
            {
                DevStateTextWriter* _pWriter;
                uint32              _depth;
                uint32              _index;
            };

            /** @brief 새 줄을 열고 이름을 씁니다. 상한이면 한 번만 끊었다고 적고 false 입니다. */
            [[nodiscard]] bool beginLine( const uint32 depth, const string_view label )
            {
                if ( _lineCount > _lineLimit )
                    return false;
                _text += "\n";
                for ( uint32 level = 0; level < depth; ++level )
                {
                    _text += "  ";
                }
                if ( _lineCount++ == _lineLimit )
                {
                    _text += "... (gv_devStateMaxLines)";
                    return false;
                }
                _text += label;
                _text += " = ";
                return true;
            }

            void writeValue( const DevValueType& type, const void* pValue, const uint32 depth )
            {
                if ( type._pVisitElements == nullptr )
                {
                    writeNamedValue( type._pGetTypeName(), pValue, depth );
                    return;
                }
                uint32 count = 0;
                type._pVisitElements( pValue, []( void* pContext, const DevValueType::Element& )
                {
                    ++*static_cast<uint32*>( pContext );
                    return true;
                }, &count );
                _text += "[";
                StringUtil::appendNumber( _text, static_cast<uint64>( count ) );
                _text += "]";
                ElementCursor cursor{ this, depth, 0 };
                type._pVisitElements( pValue, &DevStateTextWriter::visitElement, &cursor );
            }

            static bool visitElement( void* pContext, const DevValueType::Element& element )
            {
                ElementCursor& cursor = *static_cast<ElementCursor*>( pContext );
                string         label( "[" );
                if ( element._pKeyType != nullptr && element._pKeyType->_pGetTypeName != nullptr )
                    label += formatNamedValue( element._pKeyType->_pGetTypeName(), element._pKey );
                else
                    StringUtil::appendNumber( label, static_cast<uint64>( cursor._index ) );
                label += "]";
                ++cursor._index;
                if ( cursor._pWriter->beginLine( cursor._depth, label ) == false )
                    return false;
                cursor._pWriter->writeValue( *element._pType, element._pValue, cursor._depth + 1 );
                return true;
            }

            /** @brief 이름으로 답하는 값(내장 · 열거 · 값 형식)의 글입니다. 구조체면 `<형식>` 입니다. */
            static string formatNamedValue( const hashed_string& typeName, const void* pValue ) { return ReflectedValue::formatText( typeName, EnumNameCache{}.find( typeName ), pValue ); }

            void writeNamedValue( const hashed_string& typeName, const void* pValue, const uint32 depth )
            {
                const TypeInfo* const pType   = TypeRegistry::findBoundDevReflectType( typeName ); // 개발 전용 형식까지 답한다
                const bool            bStruct = pType != nullptr && pType->_pValueOps == nullptr;
                if ( bStruct == false )
                {
                    _text += formatNamedValue( typeName, pValue );
                    return;
                }
                _text += pType->_name.c_str();
                bool bOpen = true;
                pType->forEachProperty( [this, pValue, depth, &bOpen]( const PropertyInfo& prop )
                {
                    bOpen = bOpen && beginLine( depth, prop._name.view() );
                    if ( bOpen )
                        writeProperty( prop, pValue, depth + 1, false );
                } );
                vector<const PropertyInfo*> listDevProperty;
                DevStateText::collectProperties( *pType, listDevProperty );
                for ( const PropertyInfo* pProp : listDevProperty )
                {
                    if ( beginLine( depth, pProp->_name.view() ) == false )
                        return;
                    writeProperty( *pProp, pValue, depth + 1, true );
                }
            }

        private:
            string _text;
            uint32 _lineLimit;
            uint32 _lineCount;
        };
    } // namespace

    void DevStateText::collectProperties( const TypeInfo& type, vector<const PropertyInfo*>& outListProperty )
    {
        outListProperty.clear();
        const TypeInfo::Chain chain = type.getTypeChain();
        for ( uint32 index = chain.size(); index > 0; --index )
        {
            for ( const PropertyInfo& prop : chain[index - 1]->_listDevProperty )
            {
                outListProperty.push_back( &prop );
            }
        }
    }

    string DevStateText::formatProperty( const PropertyInfo& prop, const void* pInstance )
    {
        DevStateTextWriter writer{ static_cast<uint32>( MathUtil::max( static_cast<int32>( gv_devStateMaxLines ), 0 ) ) };
        writer.writeProperty( prop, pInstance, 2, true ); // `object.dump` 의 칸 줄이 한 단 들여 쓰여 있다 — 담은 값은 그 아래 단
        return writer.takeText();
    }
} // namespace sw
