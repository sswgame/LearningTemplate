#include "pch.h"

#include "Engine/System/Config/ConfigReader.h"

#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/System/Config/Serialization/ConfigText.h"
#include "Engine/System/Config/Serialization/PlatformConfigOverride.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    ReadResult ConfigReader::readConfigText( const DiskPath& path, string& outJSON )
    {
        string           layerJSON;
        const ReadResult read = FileUtil::readOptionalTextFile( path, layerJSON );
        if ( read != ReadResult::Read )
            return read;
        return PlatformConfigOverride::applyBaseFile( layerJSON, path, outJSON ) ? ReadResult::Read : ReadResult::Invalid;
    }

    AbsolutePath ConfigReader::resolveConfigPath( string_view filePath )
    {
        if ( PathUtil::isAbsolutePath( filePath ) )
            return FileUtil::toDiskPath( filePath );
        return ProcessRoots::get()._project.join( filePath );
    }

    string ConfigReader::makeSourceLabel( const utf8* pPath, const utf8* pSection )
    {
        if ( pSection == nullptr )
            return string( pPath );
        StringBuilder<constant::buffer::kMax256> builder;
        builder.appendFormat( "%#:%#", pPath, pSection );
        return builder.toString();
    }

    bool ConfigReader::readConfigJSON( void* pInstance, const TypeInfo& typeInfo, string_view jsonString, const utf8* pSourceLabel )
    {
        // 키는 대소문자를 무시해 찾고, 철자가 갈린 키(`_Width`)는 경고를 남긴다(`hashed_string::matchesWrittenName`). 문제는 모두 알린다(`SerializeReadParams::reportAs`).
        return JSONSerializer::deserialize( pInstance, typeInfo, jsonString, SerializeReadParams().reportAs( pSourceLabel ), SerializeContext::deriveFromDefault( SerializePurpose::Authoring ) ).isRead();
    }

    bool ConfigReader::readConfigXMLElement( void* pInstance, const TypeInfo& typeInfo, const XMLNode& element, const utf8* pSourceLabel )
    {
        // 키는 대소문자까지 맞아야 한다(`readConfigJSON` 과 같다).
        return XMLSerializer::deserialize( pInstance, typeInfo, element, SerializeReadParams().reportAs( pSourceLabel ), SerializeContext::deriveFromDefault( SerializePurpose::Authoring ) ).isRead();
    }

    bool ConfigReader::readConfigXMLDocument( void* pInstance, const TypeInfo& typeInfo, string_view documentXML, const utf8* pSourceLabel )
    {
        return XMLSerializer::deserialize( pInstance, typeInfo, documentXML, SerializeReadParams().reportAs( pSourceLabel ), SerializeContext::deriveFromDefault( SerializePurpose::Authoring ) ).isRead();
    }

    bool ConfigReader::collectEqualKeys( const void* pLeft, const void* pRight, const TypeInfo& typeInfo, string_view jsonString, vector<string>& outListKey )
    {
        const expected<string> leftText  = JSONSerializer::serialize( pLeft, typeInfo );
        const expected<string> rightText = JSONSerializer::serialize( pRight, typeInfo );
        if ( leftText.has_value() == false || rightText.has_value() == false )
            return false;
        const optional<vector<string>> listKey = ConfigText::findEqualKeys( jsonString, *leftText, *rightText );
        if ( listKey.has_value() == false )
            return false;
        outListKey.insert( outListKey.end(), listKey->begin(), listKey->end() );
        return true;
    }

    expected<string> ConfigReader::readSectionText( const utf8* pPath, const utf8* pSection )
    {
        // `readConfigFile` 과 같은 `readConfigText` 를 지난다. 날 글을 읽으면 `_base` 를 든 파일이 이 길에서만 모르는 키 오류가 된다.
        string           text;
        const ReadResult read = readConfigText( resolveConfigPath( pPath ), text );
        if ( read == ReadResult::Missing )
            return unexpected( Error{ Error::Type::NotFound, "the config file is missing", pPath } );
        if ( read != ReadResult::Read )
            return unexpected( Error{ Error::Type::ExternalFailure, "the config file could not be read, or its _base chain could not be merged", pPath } );
        if ( pSection == nullptr )
            return text;
        return ConfigText::extractSection( text, pPath, pSection );
    }

    expected<void> ConfigReader::validateConfig( const void* const pConfig, void ( *const pfnValidate )( const void*, ValidationContext& ), const utf8* const pSourceLabel )
    {
        ValidationContext context( pSourceLabel );
        pfnValidate( pConfig, context );
        return context.toExpected();
    }

    bool ConfigReader::reportConfigValidation( const void* const pConfig, void ( *const pfnValidate )( const void*, ValidationContext& ), const utf8* const pSourceLabel )
    {
        ValidationContext context( pSourceLabel );
        pfnValidate( pConfig, context );
        return context.report();
    }
} // namespace sw
