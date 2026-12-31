#include "pch.h"

#include "Programs/ReflectionParser/Emit/CodeGenerator.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Programs/ReflectionParser/Emit/EditorMetadataGenerator.h"
#include "Programs/ReflectionParser/Emit/EnumDescGenerator.h"
#include "Programs/ReflectionParser/Emit/FunctionDescGenerator.h"
#include "Programs/ReflectionParser/Emit/TypeDescGenerator.h"
#include "Programs/ReflectionParser/Parse/ParsedHeader.h"
#include "Programs/ReflectionParser/Run/ParserSession.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    namespace
    {
        /** @brief 리플렉션 타입이 없는 입력의 산출물 글입니다(.gen.cpp · .cpp.gen.inl 공통). */
        string makeNoTypesText( const string& sourceFilePath )
        {
            CodeEmitBuffer buffer;
            buffer.appendFormat( "// No reflected types found in %#\n", sourceFilePath );
            return buffer.toString();
        }
    } // namespace

    CodeGenerator::CodeGenerator( const ParsedHeader& header, const LayoutSchemaGenerator& layoutSchema, string sourceFilePath, string outputFilePath, const ParserSession& session,
                                  string moduleName )
        : _header{ header }
        , _layoutSchema{ layoutSchema }
        , _session{ session }
        , _sourceFilePath{ std::move( sourceFilePath ) }
        , _outputFilePath{ std::move( outputFilePath ) }
        , _moduleName{ std::move( moduleName ) }
    {
    }

    string CodeGenerator::makeSourceText() const
    {
        if ( _header._listType.empty() && _header._listEnum.empty() )
            return makeNoTypesText( _sourceFilePath );

        CodeEmitBuffer buffer;
        emitFileHeader( buffer );
        emitRegistrationBody( buffer );
        return buffer.toString();
    }

    string CodeGenerator::makeInlineText() const
    {
        if ( _header._listType.empty() && _header._listEnum.empty() )
            return makeNoTypesText( _sourceFilePath );

        CodeEmitBuffer buffer;
        // 원본을 include 하지 않는다. 이 파일은 원본(.cpp)의 끝에서 그 .cpp 안으로 들어간다.
        buffer.appendFormat( "%#\n// Source: %#\n// Include this file at the end of the source, at global scope.\n\n", sw::config::kTextReflectionBanner, _sourceFilePath );
        // 파서가 그 .cpp 를 다시 읽을 때 지난 생성 글을 보지 않게 한다. 지운 형식을 가리키는 옛 등록 코드가 파싱을 깨뜨린다.
        buffer.appendFormat( "%#\n", emitdirective::kIfndefParser );
        // 열거만 있으면 선언 헤더 셋으로 족하다(`DescProvider` 선언까지 — 원본이 `ReflectionEnumMacros.h` 만 봐도 선다). 형식이 있어도 Engine 아래 층(`--below-engine`)은
        // Foundation 몫만 넣는다 — Engine 헤더는 층 가드에 걸린다.
        if ( _header._listType.empty() )
        {
            buffer.append( "#include \"Foundation/Reflection/DescAutoRegister.h\"\n#include \"Foundation/Reflection/ReflectionMacros.h\"\n#include \"Foundation/Reflection/TypeDesc.h\"\n" );
        }
        else
        {
            buffer.append( emitdirective::kFoundationIncludeLine );
            if ( _session._bBelowEngine == false )
                buffer.append( emitdirective::kEngineIncludeLine );
        }
        buffer.append( "\n" );
        emitRegistrationBody( buffer );
        // 에디터 메타데이터는 헤더 입력이면 따로 짓는 개발 전용 단위다. 여기서는 따로 지을 수 없어 배포 구성에서 전처리로 뺀다.
        buffer.appendFormat( "%#\n", emitdirective::kIfNotShipping );
        EditorMetadataGenerator( _header, _sourceFilePath, _session ).emitEditorMetadata( buffer );
        buffer.appendFormat( "#endif // !defined( SW_SHIPPING )\n%#\n", emitdirective::kEndif );
        return buffer.toString();
    }

    string CodeGenerator::makeEditorMetadataText() const
    {
        CodeEmitBuffer buffer;
        EditorMetadataGenerator( _header, _sourceFilePath, _session ).emitEditorMetadata( buffer );
        return buffer.toString();
    }

    void CodeGenerator::emitRegistrationBody( CodeEmitBuffer& buffer ) const
    {
        // 컴포넌트 생성 함수(`GameObject::addComponentForReflection`)가 있는 산출물만 월드의 헤더를 넣는다 — 아래 층 .cpp 의 형식은 컴포넌트일 수 없어 층 가드에 걸리지 않는다.
        const bool bComponentFactory = ContainerUtil::containsIf( _header._listType, []( const ParsedTypeInfo& typeInfo )
        { return typeInfo.needsComponentFactory(); } );
        if ( bComponentFactory )
            buffer.append( "#include \"Engine/World/Object/GameObject/GameObject.h\"\n\n" );
        // 타입 핸들 인자의 확인(`ComponentHandleArgument`)은 씬 매니저를 보므로, 그런 인자가 있는 산출물만 그 헤더를 넣는다(모든 .gen.cpp 가 매니저를 끌어오지 않는다).
        const bool bHandleArgument = ContainerUtil::containsIf( _header._listType, &FunctionDescGenerator::hasHandleArgument );
        if ( bHandleArgument )
            buffer.append( "#include \"Engine/World/Object/GameObject/ComponentHandleArgument.h\"\n\n" );
        // 일괄 틱 등록도 같은 규칙이다 — 그런 타입이 있는 산출물만 레지스트리 헤더를 넣는다.
        const bool bTickBatch = ContainerUtil::containsIf( _header._listType, []( const ParsedTypeInfo& typeInfo )
        { return typeInfo.needsTickRegistration(); } );
        if ( bTickBatch )
            buffer.append( "#include \"Engine/World/Object/GameObject/Tick/TickBatchRegistrySubsystem.h\"\n\n" );
        // 값 형식의 상태 코덱을 묶는 칸이 있는 산출물만 `StateIO.h` 를 넣는다(공통 머리는 끌지 않는다).
        const TypeDescGenerator typeGenerator( _layoutSchema, _session, _moduleName );
        const bool              bStateValue = ContainerUtil::containsIf( _header._listType, [&typeGenerator]( const ParsedTypeInfo& typeInfo )
        { return typeGenerator.hasStateValueProperty( typeInfo ); } );
        if ( bStateValue )
            buffer.append( "#include \"Engine/Data/Serialization/Serializer/StateIO.h\"\n\n" );
        // 값 형식의 함수 표(`REFLECT( Value )`)도 그런 타입이 있는 산출물만 넣는다.
        const bool bValueType = ContainerUtil::containsIf( _header._listType, []( const ParsedTypeInfo& typeInfo )
        { return typeInfo._bValue; } );
        if ( bValueType )
            buffer.append( "#include \"Foundation/Reflection/ReflectValueOps.h\"\n\n" );
        // 개발 메서드 표(`FUNCTION( TestCallable )`)가 있는 산출물만 서명 키 틀을 넣는다.
        const bool bDevMethod = ContainerUtil::containsIf( _header._listType, []( const ParsedTypeInfo& typeInfo )
        { return typeInfo._listDevMethod.empty() == false; } );
        // 값 형식 묶음을 묶는 개발 구성 칸이 있는 산출물만 그 틀을 넣는다.
        const bool bDevValueType = ContainerUtil::containsIf( _header._listType, []( const ParsedTypeInfo& typeInfo )
        { return ContainerUtil::containsIf( typeInfo._listDevProperty, []( const ParsedPropertyInfo& prop )
          { return prop._bDevValueType == SW_TRUE; } ); } );
        if ( bDevMethod || bDevValueType )
        {
            buffer.appendFormat( "%#\n", emitdirective::kIfNotShipping );
            if ( bDevMethod )
                buffer.append( "#include \"Foundation/Reflection/DevMethodSignature.h\"\n" );
            if ( bDevValueType )
                buffer.append( "#include \"Foundation/Reflection/DevValueType.h\"\n" );
            buffer.appendFormat( "%#\n\n", emitdirective::kEndif );
        }
        buffer.append( emitdirective::kGeneratedNsOpen );
        for ( size_t typeIndex = 0; typeIndex < _header._listType.size(); ++typeIndex )
        {
            typeGenerator.emitTypeAutoRegister( buffer, _header._listType[typeIndex], typeIndex );
            typeGenerator.emitTickBatchRegistration( buffer, _header._listType[typeIndex] );
        }
        const EnumDescGenerator enumGenerator( _sourceFilePath, _outputFilePath, _moduleName );
        for ( const ParsedEnumInfo& enumInfo : _header._listEnum )
        {
            enumGenerator.emitEnumAutoRegister( buffer, enumInfo );
        }
        buffer.append( emitdirective::kGeneratedNsClose );
    }

    void CodeGenerator::emitFileHeader( CodeEmitBuffer& outBuffer ) const
    {
        outBuffer.appendFormat( "%#\n// Source: %#\n\n#include \"pch.h\"\n", sw::config::kTextReflectionBanner, _sourceFilePath );
        outBuffer.append( emitdirective::kFoundationIncludeLine );
        outBuffer.append( emitdirective::kEngineIncludeLine );
        outBuffer.appendFormat( "#include \"%#\"\n", _sourceFilePath );
    }
} // namespace sw
