#include "pch.h"

#include "Programs/ReflectionParser/Emit/EnumDescGenerator.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Programs/ReflectionParser/Emit/GeneratedFileUtil.h"
#include "Programs/ReflectionParser/Parse/ParsedHeader.h"
#include "Programs/ReflectionParser/TypeMap/TypeNameMap.h"

namespace sw
{
    EnumDescGenerator::EnumDescGenerator( const string_view sourceFilePath, const string_view outputFilePath, const string_view moduleName )
        : _sourceFilePath{ sourceFilePath }
        , _outputFilePath{ outputFilePath }
        , _moduleName{ moduleName }
    {
    }

    vector<string> EnumDescGenerator::collectFlagEnums( const ParsedHeader& header )
    {
        vector<string> listFlagEnum;
        // 비트 연산자는 enum 마다 만들지 않고 `Core/Base/EnumUtil.h` 의 `sw::EnumUtil::IsBitFlagEnum<E>` 특수화 한 줄로 켠다(우산 `FlagOps.gen.h` 가 낸다).
        for ( const ParsedEnumInfo& enumInfo : header._listEnum )
        {
            if ( enumInfo._bIsBitFlag == false )
                continue;

            if ( enumInfo._bNamespaceScope == SW_FALSE )
            {
                // 우산은 열거형을 밖에서 다시 선언해야 하는데 클래스 안 · 이름 없는 이름공간의 열거형은 그럴 수 없어 비트 연산자 트레이트만 만들지 못한다. 레지스트리의
                // 비트플래그 표시(`EnumInfo::_bIsBitFlag`)는 그와 무관하게 유효하고, `|` · `&` 를 쓰면 그 자리에서 컴파일이 막힌다.
                // 정상 빌드에도 나오는 줄이라 빌드 로그 분류가 진단으로 세지 않게 `error:` · `note:` 를 달지 않는다.
                SW_LOG_INFO_ID( "CodeGenerator.ENUMFlagsNotDeclarable",
                                "%#: ENUM(Flags) 가 클래스 안이나 이름 없는 이름공간에 있어 비트 연산자를 만들지 않습니다(레지스트리의 비트 플래그 표시는 남습니다). 이름 있는 이름공간에 두면 만듭니다: %#",
                                enumInfo._site, enumInfo._fullyQualifiedName );
                continue;
            }

            StringBuilder<constant::buffer::kMax512> line;
            line.appendFormat( "%#\t%#", enumInfo._underlyingType, enumInfo._fullyQualifiedName );
            listFlagEnum.push_back( line.toString() );
        }
        return listFlagEnum;
    }

    void EnumDescGenerator::emitFlagTrait( CodeEmit& emit, const string_view flagEnum )
    {
        const size_t      tab                = flagEnum.find( '\t' );
        const string_view underlyingType     = flagEnum.substr( 0, tab );
        const string_view fullyQualifiedName = flagEnum.substr( tab + 1 );
        string_view       namespacePath;
        const string_view enumName = TypeSpelling::splitLastScope( fullyQualifiedName, namespacePath );

        // 원본 헤더를 include 하지 않고 전방 선언한다(불투명 열거형 선언은 완전한 타입이라 특수화에 충분하다). 우산은 타깃의 모든 TU 에 `/FI` 로 들어가므로
        // 원본을 들이면 그 헤더가 끌어오는 것이 다른 헤더들의 include 누락을 통째로 가린다.
        if ( namespacePath.empty() )
            emit.linef( "enum class %# : %#;", enumName, underlyingType );
        else
            emit.linef( "namespace %# { enum class %# : %#; }", namespacePath, enumName, underlyingType );
        emit.linef( "template <> struct sw::EnumUtil::IsBitFlagEnum<%#> : std::true_type {};", fullyQualifiedName );
    }

    void EnumDescGenerator::emitEnumAutoRegister( CodeEmitBuffer& outBuffer, const ParsedEnumInfo& enumInfo ) const
    {
        const string typeIdentifier = CodeEmit::sanitizeIdentifier( enumInfo._fullyQualifiedName );

        const ParsedEnumeratorInfo* pInvalidEn = enumInfo.findEnumerator( enumInfo._invalidEnumerator );
        const ParsedEnumeratorInfo* pCountEn   = enumInfo.findEnumerator( enumInfo._countEnumerator );

        // 열거형마다 맵 초기화를 펼치지 않고 항목 표(이름 · 값 배열) 하나만 낸다. 이름 표 · 값 표 · 인덱스 목록은 런타임이 이 표에서 짓는다(`EnumInfo::createFromDesc`).
        // 값은 숫자로 박지 않고 컴파일러가 계산하게 한다. libclang 의 값은 부호 있는 64 비트라 `uint8` 의 0x80 이 -128 로 적혔고,
        // 런타임은 그것을 128 로 읽어 이름을 잃었다(`EnumInfo::readValueFromMemory`). 열거자 자체를 넓히면 밑바탕 타입의 부호를 따른다.
        // 인덱스 목록도 그 값으로 지으므로 libclang 의 값과 대조하는 `static_assert` 가 필요 없다.
        CodeEmitBuffer tableBuffer;
        CodeEmit       tableEmit( tableBuffer );
        tableEmit.push( 3 );
        const auto emitTable = [&tableEmit]( const utf8* pTableName, const auto& emitRows )
        {
            tableEmit.linef( "static constexpr ::sw::NamedValue<int64> %#[] = {", pTableName );
            tableEmit.push();
            emitRows();
            tableEmit.pop();
            tableEmit.line( "};" );
        };
        if ( enumInfo._listEnumerator.empty() == false )
        {
            emitTable( "kArrEntry", [&]
            {
                for ( const ParsedEnumeratorInfo& en : enumInfo._listEnumerator )
                {
                    tableEmit.linef( "{ %#, static_cast<int64>( E::%# ) },", CodeEmit::quoted( en._name ), en._name );
                }
            } );
        }

        // 옛 열거자 이름(이름 변경 · 지운 열거자의 대체)은 지금 이름과 따로 둔다. 읽기는 지금 이름에 없을 때만 이 표를 본다. 대상은 `AstVisitor` 가 이미 확인했다.
        const bool bHasRedirect = enumInfo._listValueAlias.empty() == false;
        if ( bHasRedirect )
        {
            emitTable( "kArrRedirect", [&]
            {
                for ( const auto& [oldName, targetName] : enumInfo._listValueAlias )
                {
                    const ParsedEnumeratorInfo* pTarget = enumInfo.findEnumerator( targetName );
                    tableEmit.linef( "{ %#, static_cast<int64>( E::%# ) },", CodeEmit::quoted( oldName ), pTarget->_name );
                }
            } );
        }

        // 열거자 고정 글(`ENUMERATOR( Text = … )`)은 글 → 값 표로 낸다. 모두 적었는지 · 겹치지 않는지는 `DeclarationValidator::validateEnumeratorTexts` 가 이미 봤다.
        const bool bHasText = ContainerUtil::containsIf( enumInfo._listEnumerator, []( const ParsedEnumeratorInfo& en )
        { return en._text.empty() == false; } );
        if ( bHasText )
        {
            emitTable( "kArrText", [&]()
            {
                for ( const ParsedEnumeratorInfo& en : enumInfo._listEnumerator )
                {
                    if ( en._text.empty() == false )
                        tableEmit.linef( "{ %#, static_cast<int64>( E::%# ) },", CodeEmit::quoted( en._text ), en._name );
                }
            } );
        }

        StringBuilder<constant::buffer::kMax64> aliases;
        const vector<string>                    listAlias = CodeEmit::makeAliasList( enumInfo._listAlias, enumInfo._fullyQualifiedName );
        if ( listAlias.empty() == false )
        {
            tableEmit.textTable( "kArrEnumAlias", listAlias );
            aliases.appendFormat( ", kArrEnumAlias, %#u", static_cast<uint32>( listAlias.size() ) );
        }
        // `_listText` · `_data` 는 별칭 칸 뒤의 칸이다. 앞 칸이 비어도 자리를 채워야 닿는다.
        const bool bHasData       = enumInfo._dataTypeName.empty() == false;
        const bool bHasTailColumn = bHasText || bHasData;
        if ( bHasTailColumn && listAlias.empty() )
            aliases.append( ", nullptr, 0" );
        if ( bHasTailColumn )
            aliases.append( bHasText ? ", kArrText" : ", {}" );
        if ( bHasData )
            aliases.append( ", ::sw::EnumDataDesc::of( kArrData )" );

        // 열거형의 커스텀 메타는 에디터 메타데이터다 — 개발 전용 단위가 낸다(`makeEditorMetadataText`).
        string       keyDeclaration;
        const string descProviderKey = CodeEmit::makeDescProviderKey( enumInfo._bHidden == SW_TRUE, true, typeIdentifier, enumInfo._fullyQualifiedName, keyDeclaration );
        outBuffer.append( keyDeclaration );
        // 숨은 열거는 등록기 본문이 이름을 쓸 수 없다. 바깥 형식의 friend 를 요구하지 않고 명시적 인스턴스화로 형식을 받아 온다(`HiddenEnumReveal`).
        StringBuilder<constant::buffer::kMax512> typeText;
        if ( enumInfo._bHidden == SW_TRUE )
        {
            outBuffer.appendFormat( "\ttemplate struct HiddenEnumReveal<%#, ::%#>;\n", descProviderKey, enumInfo._fullyQualifiedName );
            typeText.appendFormat( "typename decltype( revealHiddenEnum( %#{} ) )::Type", descProviderKey );
        }
        else
        {
            typeText.appendFormat( "::%#", enumInfo._fullyQualifiedName );
        }
        outBuffer.appendFormat( "\t// ── %#\n\ttemplate <>\n\tstruct DescProvider<%#>\n\t{\n\t\tstatic const ::sw::EnumInfoDesc& getDesc()\n\t\t{\n\t\t\tusing E = %#;\n%#",
                                enumInfo._fullyQualifiedName, descProviderKey, typeText.view(), tableBuffer.view() );
        emitEnumDataTable( outBuffer, enumInfo );
        outBuffer.appendFormat( "\t\t\tstatic constexpr ::sw::EnumInfoDesc kEnum{ \"%#\", \"%#\", \"%#\", %#, %#, %#, %#, %#, sizeof( E ), std::is_signed_v<std::underlying_type_t<E>>%# };\n",
                                enumInfo._name, enumInfo._fullyQualifiedName, _moduleName, enumInfo._listEnumerator.empty() ? "{}" : "kArrEntry",
                                bHasRedirect ? "kArrRedirect" : "{}", pInvalidEn != nullptr ? CodeEmit::quoted( pInvalidEn->_name ) : string( "nullptr" ),
                                pCountEn != nullptr ? CodeEmit::quoted( pCountEn->_name ) : string( "nullptr" ), enumInfo._bIsBitFlag ? "true" : "false", aliases.view() );
        outBuffer.appendFormat( "\t\t\treturn kEnum;\n\t\t}\n\t};\n\tstatic ::sw::EnumAutoRegister s_%#_autoRegister{ &DescProvider<%#>::getDesc };\n\n", typeIdentifier, descProviderKey );
    }

    void EnumDescGenerator::emitEnumDataTable( CodeEmitBuffer& outBuffer, const ParsedEnumInfo& enumInfo ) const
    {
        if ( enumInfo._dataTypeName.empty() )
            return;
        CodeEmit emit( outBuffer );
        emit.push( 3 );
        // 생성 이름공간은 `sw` 안이라 `sw` 의 이름은 그대로 닿는다. 다른 이름공간의 열거면 값이 그 이름공간의 이름을 선언에서 쓰던 대로 쓰게 한다.
        const string_view qualifiedName = enumInfo._fullyQualifiedName;
        const string_view scope         = qualifiedName.substr( 0, qualifiedName.size() - enumInfo._name.size() ); // `sw::editor::`, 전역이면 빈 글
        if ( scope.empty() == false && scope != TypeSpelling::kEngineScopePrefix )
            emit.linef( "using namespace ::%#;", scope.substr( 0, scope.rfind( "::" ) ) );
        emit.linef( "using EnumData = %#;", enumInfo._dataTypeName );
        for ( const ParsedEnumeratorInfo& en : enumInfo._listEnumerator )
        {
            if ( en._data.empty() )
                continue;
            emit.linef( "#line %# %#", en._line, CodeEmit::quoted( _sourceFilePath ) );
            emit.linef( "static constexpr EnumData kData_%# = %#;", en._name, en._data );
        }
        const size_t lineCount = ContainerUtil::countIf( outBuffer.view(), []( const utf8 character )
        { return character == '\n'; } );
        emit.linef( "#line %# %#", lineCount + 2, CodeEmit::quoted( _outputFilePath ) ); // `#line` 은 제 다음 줄의 번호를 정한다
        emit.line( "static constexpr auto kArrData = ::sw::EnumArray<E, EnumData>::makeKeyed( {" );
        emit.push();
        for ( const ParsedEnumeratorInfo& en : enumInfo._listEnumerator )
        {
            if ( en._data.empty() == false )
                emit.linef( "{ E::%#, kData_%# },", en._name, en._name );
        }
        emit.pop();
        emit.line( "} );" );
    }
} // namespace sw
