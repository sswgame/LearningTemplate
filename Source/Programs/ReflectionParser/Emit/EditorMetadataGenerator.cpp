#include "pch.h"

#include "Programs/ReflectionParser/Emit/EditorMetadataGenerator.h"

#include "Core/Base/TypeAliases.h"
#include "Core/String/StringBuilder.h"

#include "Programs/ReflectionParser/Emit/FunctionDescGenerator.h"
#include "Programs/ReflectionParser/Emit/GeneratedFileUtil.h"
#include "Programs/ReflectionParser/Parse/AnnotationLookup.h"
#include "Programs/ReflectionParser/Parse/ParsedHeader.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    namespace
    {
        struct EditorMetadataGeneratorInternal
        {
            /** @brief 에디터 메타데이터 한 묶음을 개발 전용 단위의 줄(`EditorMetadataRowTable::Row`)들로 더합니다. @p nameExpr 은 대상의 이름 글(타입 · 열거형 자신이면 `nullptr`)입니다. */
            static void appendEditorRows( vector<string>& outListRow, const utf8* pTarget, const string& nameExpr, const AnnotationOutput& output )
            {
                const auto append = [&outListRow]( const string_view row )
                { outListRow.push_back( string( row ) ); };
                for ( const auto& [field, text] : output._listText )
                {
                    StringBuilder<constant::buffer::kMax512> row;
                    row.appendFormat( "{ Row::Target::%#, Row::%#::%#, %#, %# },", pTarget, output._pFieldEnum, field, nameExpr, CodeEmit::quoted( text ) );
                    append( row.view() );
                }
                for ( const string& flag : output._listFlag )
                {
                    StringBuilder<constant::buffer::kMax256> row;
                    row.appendFormat( "{ Row::Target::%#, Row::%#::%#, %# },", pTarget, output._pFieldEnum, flag, nameExpr );
                    append( row.view() );
                }
                for ( const auto& [key, value] : output._listCustomMeta )
                {
                    StringBuilder<constant::buffer::kMax512> row;
                    row.appendFormat( "{ Row::Target::%#, Row::%#::Meta, %#, %#, %# },", pTarget, output._pFieldEnum, nameExpr, CodeEmit::quoted( value ), CodeEmit::quoted( key ) );
                    append( row.view() );
                }
                for ( const auto& [field, number] : output._listNumber )
                {
                    StringBuilder<constant::buffer::kMax256> row;
                    row.appendFormat( "{ Row::Target::%#, Row::%#::%#, %#, nullptr, nullptr, %# },", pTarget, output._pFieldEnum, field, nameExpr, CodeEmit::floatLiteral( number ) );
                    append( row.view() );
                }
            }

            /** @brief 에디터 메타데이터 줄 표와 정적 등록(@p pType 는 `Type` · `Enum`)을 출력합니다. 줄이 없으면 아무것도 쓰지 않고 false 입니다. */
            static bool emitEditorRowTable( CodeEmit& emit, const string& fullyQualifiedName, const utf8* pType, const vector<string>& listRow )
            {
                if ( listRow.empty() )
                    return false;
                const string id = CodeEmit::sanitizeIdentifier( fullyQualifiedName );
                emit.linef( "// ── %#", fullyQualifiedName );
                emit.linef( "static constexpr Row kArrRow_%#[] =", id );
                emit.line( "{" );
                emit.push();
                for ( const string& row : listRow )
                {
                    emit.line( row );
                }
                emit.pop();
                emit.line( "};" );
                emit.linef( "static const ::sw::%#EditorMetadataSource    s_%#_editorMetadata{ { %#, kArrRow_%#, %#u } };", pType, id, CodeEmit::quoted( fullyQualifiedName ), id,
                            static_cast<uint32>( listRow.size() ) );
                emit.linef( "static const ::sw::%#EditorMetadataSource::AutoRegister s_%#_editorMetadataAutoRegister{ &s_%#_editorMetadata };", pType, id, id );
                emit.blank();
                return true;
            }
        };
    } // namespace

    EditorMetadataGenerator::EditorMetadataGenerator( const ParsedHeader& header, const string_view sourceFilePath, const ParserSession& session )
        : _header{ header }
        , _sourceFilePath{ sourceFilePath }
        , _session{ session }
    {
    }

    void EditorMetadataGenerator::emitEditorMetadata( CodeEmitBuffer& buffer ) const
    {
        buffer.appendFormat( "%#\n// Source: %#\n", sw::config::kTextReflectionBanner, _sourceFilePath );
        buffer.append( "// 개발 전용 단위 — 에디터 메타데이터(표시 · 편집 필드, 슬라이더 범위) 줄 표를 정적 등록으로 올린다. 배포 구성은 짓지 않는다(언리얼 WITH_METADATA 와 같은 자리).\n\n"
                       "#include \"pch.h\"\n"
                       "#include \"Core/Registry/RegistrationList.h\"\n"
                       "#include \"Foundation/Reflection/PropertyEditorMetadata.h\"\n\n"
                       "namespace sw::generated::editormetadata\n"
                       "{\n"
                       "using Row = ::sw::EditorMetadataRowTable::Row;\n\n" );
        CodeEmit emit( buffer );
        bool     bAny = false;
        for ( const ParsedTypeInfo& typeInfo : _header._listType )
        {
            vector<string> listRow;
            collectTypeEditorRows( typeInfo, listRow );
            bAny = EditorMetadataGeneratorInternal::emitEditorRowTable( emit, typeInfo._fullyQualifiedName, "Type", listRow ) || bAny;
        }
        for ( const ParsedEnumInfo& enumInfo : _header._listEnum )
        {
            vector<string>   listRow;
            AnnotationOutput enumOutput = AnnotationOutput::collectEditor( enumInfo );
            EditorMetadataGeneratorInternal::appendEditorRows( listRow, "Enum", "nullptr", enumOutput );
            // 열거자마다의 표시 메타(`ENUMERATOR( … )`)는 열거자 이름으로 단다 — 적은 열거자만.
            for ( const ParsedEnumeratorInfo& enumerator : enumInfo._listEnumerator )
            {
                AnnotationOutput output = AnnotationOutput::collectEditor( enumerator );
                EditorMetadataGeneratorInternal::appendEditorRows( listRow, "Enumerator", CodeEmit::quoted( enumerator._name ), output );
            }
            bAny = EditorMetadataGeneratorInternal::emitEditorRowTable( emit, enumInfo._fullyQualifiedName, "Enum", listRow ) || bAny;
        }
        if ( bAny == false )
            emit.linef( "// No editor metadata in %#", _sourceFilePath );
        buffer.append( "} // namespace sw::generated::editormetadata\n" );
    }

    void EditorMetadataGenerator::collectTypeEditorRows( const ParsedTypeInfo& typeInfo, vector<string>& outListRow ) const
    {
        AnnotationOutput typeOutput = AnnotationOutput::collectEditor( typeInfo );
        EditorMetadataGeneratorInternal::appendEditorRows( outListRow, "Type", "nullptr", typeOutput );

        // 이름은 등록 단위와 같다 — 프로퍼티 · 이벤트는 이름, 메서드는 찾는 이름(`FunctionInfo::_hashName`, 생성자는 `makeCtorLookupName`).
        const auto appendProperty = [&outListRow]( const ParsedPropertyInfo& prop, const utf8* pTarget )
        {
            EditorMetadataGeneratorInternal::appendEditorRows( outListRow, pTarget, CodeEmit::quoted( prop._name ), AnnotationOutput::collectEditor( prop ) );
        };
        for ( const ParsedPropertyInfo& prop : typeInfo._listProperty )
        {
            appendProperty( prop, "Property" );
        }
        for ( const ParsedTypeInfo::EventInfo& event : typeInfo._listEvent )
        {
            appendProperty( event._annotation, "Event" );
        }
        for ( const ParsedFunctionInfo& method : typeInfo._listMethod )
        {
            AnnotationOutput output     = AnnotationOutput::collectEditor( method );
            const string     lookupName = ( method._bConstructor != SW_FALSE ) ? FunctionDescGenerator::makeCtorLookupName( method, _session ) : method._name;
            EditorMetadataGeneratorInternal::appendEditorRows( outListRow, "Function", CodeEmit::quoted( lookupName ), output );
        }
    }
} // namespace sw
