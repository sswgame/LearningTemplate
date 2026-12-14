#include "pch.h"

#include "Editor/Common/Asset/Texture/TextureImportConfig.h"

#include "Core/Base/ReadResult.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Asset/AssetImportDigestUtil.h"
#include "Editor/Common/Asset/Texture/TextureImporter.h"

#include "Engine/Asset/Image/DDSFormat.h"
#include "Engine/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/JSON/JSONFields.h"
#include "Engine/Serialization/Reference/AssetDatabase.h"

#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 형식 표의 한 줄입니다 — 임포터가 써 내는 DXGI 번호와 sRGB 짝입니다. 이름(로그 · 규칙 파일의 `format`)은 로더 표(`DDSFormat::getFormatTable`)가 가진다.
         *          임포터가 써 내는 번호가 모두 로더 표에 있는지는 테스트 `EditorTexturePipelineTest.ImportFormatsAreInTheLoaderTable` 이 본다(없으면 낸 DDS 를 로더가 읽지 못한다).
         * @details sRGB 짝이 없으면 `_srgbDXGIFormat` 이 `_dxgiFormat` 과 같다. 번호는 `dxgiformat.h` 의 값이다(이 파일은 DirectXTex 를 끌어오지 않는다).
         */
        struct TextureImportFormatEntry
        {
            TextureImportFormat _format;
            uint32              _dxgiFormat;
            uint32              _srgbDXGIFormat;
        };
        static constexpr TextureImportFormatEntry kArrTextureImportFormatEntry[] = {
            {              TextureImportFormat::BC1, 71, 72},
            {              TextureImportFormat::BC3, 77, 78},
            {              TextureImportFormat::BC4, 80, 80},
            {              TextureImportFormat::BC5, 83, 83},
            {             TextureImportFormat::BC6H, 95, 95},
            {              TextureImportFormat::BC7, 98, 99},
            {         TextureImportFormat::B8G8R8A8, 87, 91},
            {         TextureImportFormat::R8G8B8A8, 28, 29},
            {TextureImportFormat::R16G16B16A16Float, 10, 10},
            {               TextureImportFormat::R8, 61, 61},
        };

        /** @brief 규칙 @p rule 이 sRGB 로 읽는데 형식에 sRGB 짝이 없는지입니다. 그런 규칙은 읽기 오류다(선형으로 조용히 굽지 않는다). */
        [[nodiscard]] bool isSRGBWithoutPairInternal( const TextureImportRule& rule )
        {
            return rule._bSRGB == SW_TRUE && TextureImportFormatTable::hasSRGBPair( rule._format ) == false;
        }

        /** @brief @p format 의 표 줄입니다. 표는 열거자를 모두 담는다. */
        [[nodiscard]] const TextureImportFormatEntry& findFormatEntryInternal( TextureImportFormat format )
        {
            for ( const TextureImportFormatEntry& entry : kArrTextureImportFormatEntry )
            {
                if ( entry._format == format )
                    return entry;
            }
            SW_ASSERT( false ); // 표는 열거자를 모두 담는다
            return kArrTextureImportFormatEntry[0];
        }

        /** @brief 고를 수 있는 쓰임 이름을 쉼표로 이은 글입니다(오류 글에 싣는다). */
        [[nodiscard]] string makeKindListInternal()
        {
            StringBuilder<constant::buffer::kMax256> text;
            const EnumInfo* const                    pKindInfo = findEnumInfo<TextureKind>();
            for ( size_t index = 0; pKindInfo != nullptr && index < pKindInfo->_listEnumerator.size(); ++index )
            {
                text.appendFormat( "%#%#", index == 0 ? "" : ", ", pKindInfo->_listEnumerator[index]._name );
            }
            return string( text.view() );
        }
    } // namespace

    TextureImportConfig::TextureImportConfig()
        : _listKindRule{}
    {
    }

    bool TextureImportConfig::loadFromFile( const AbsolutePath& configPath )
    {
        string text;
        if ( FileUtil::readOptionalTextFile( configPath, text ) != ReadResult::Read || text.empty() )
        {
            SW_LOG_ERROR_ID( "TextureImportConfig.FailedReadTextureImportConfigFile", "Failed to read TextureImportConfig file: %#", configPath.str() );
            return false;
        }
        return load( text, SerializeFormat::JSON );
    }

    bool TextureImportConfig::load( string_view text, SerializeFormat format )
    {
        if ( format != SerializeFormat::JSON )
        {
            SW_LOG_ERROR_ID( "TextureImportConfig.UnsupportedFormat", "TextureImportConfig reads JSON only." );
            return false;
        }
        return StagedRead::into( *this, [text]( TextureImportConfig& staged )
        { return staged.readJSONString( text ); } );
    }

    bool TextureImportConfig::readJSONString( string_view jsonString )
    {
        JSONDocument doc;
        if ( doc.parse( jsonString ) == false )
        {
            SW_LOG_ERROR_ID( "TextureImportConfig.FailedParseTextureImportConfigJSON", "Failed to parse TextureImportConfig JSON." );
            return false;
        }

        const JSONValue root = doc.getRoot();
        if ( root.isObject() == false )
        {
            SW_LOG_ERROR_ID( "TextureImportConfig.TextureImportConfigRootNotObject", "TextureImportConfig root is not an object." );
            return false;
        }

        if ( JSONFields::hasOnlyKnownKeys( root, { "kinds" }, "TextureImportConfig" ) == false )
            return false;
        const JSONValue kindsValue = root.get( "kinds" );
        if ( kindsValue.isObject() == false )
        {
            SW_LOG_ERROR_ID( "TextureImportConfig.KindsMissing", "TextureImportConfig: \"kinds\" 객체(쓰임마다 압축 설정)가 없습니다." );
            return false;
        }
        const EnumInfo* const pKindInfo = findEnumInfo<TextureKind>();
        if ( pKindInfo == nullptr )
        {
            SW_LOG_ERROR_ID( "TextureImportConfig.KindEnumMissing", "TextureImportConfig: TextureKind 열거가 등록되지 않았습니다(리플렉션 등록 결함)." );
            return false;
        }

        // 쓰임마다 한 번씩 읽는다. 모르는 이름 · 빠진 쓰임은 로드 오류다(빠진 쓰임을 기본값으로 구우면 결과가 말없이 바뀐다).
        const size_t  kindCount = pKindInfo->_listEnumerator.size();
        vector<uint8> listRead( kindCount, uint8{ 0 } );
        _listKindRule.assign( kindCount, TextureImportRule{} );
        for ( const string& name : kindsValue.getMemberNames() )
        {
            const optional<TextureKind> kind  = tryParseEnum<TextureKind>( name );
            const size_t                index = kind.has_value() ? static_cast<size_t>( *kind ) : kindCount;
            if ( index >= kindCount )
            {
                SW_LOG_ERROR_ID( "TextureImportConfig.UnknownKind", "TextureImportConfig: '%#' 는 텍스처 쓰임(TextureKind)이 아닙니다. 고를 수 있는 쓰임: %#", name, makeKindListInternal() );
                return false;
            }
            TextureImportRule& rule = _listKindRule[index];
            rule._kind              = *kind;
            StringBuilder<constant::buffer::kMax128> label;
            label.appendFormat( "TextureImportConfig kind '%#'", name );
            if ( JSONFields::overlayProperties( kindsValue.get( name ), rule, label.view() ) == false )
                return false;
            if ( rule._kind != *kind )
            {
                SW_LOG_ERROR_ID( "TextureImportConfig.KindEntryNamesOtherKind", "%#: 쓰임 항목 안에 다른 kind 를 적었습니다.", label.view() );
                return false;
            }
            // 곁 파일 이름은 원본 하나의 짝이다. 쓰임 값에 두면 그 쓰임의 모든 원본이 같은 파일을 읽는다.
            if ( rule._normalRoughnessSource.empty() == false || rule._listChannelSource.empty() == false )
            {
                SW_LOG_ERROR_ID( "TextureImportConfig.FileSettingInKind", "%#: normalRoughnessSource · channelSources 는 원본 곁 파일을 적는 칸이라 그 원본 .meta 에 둡니다.", label.view() );
                return false;
            }
            if ( isSRGBWithoutPairInternal( rule ) )
            {
                SW_LOG_ERROR_ID( "TextureImportConfig.SRGBWithoutPair", "%#: sRGB is true but format %# has no sRGB pair. Set \"sRGB\": false.", label.view(), TextureImportFormatTable::getName( rule._format ) );
                return false;
            }
            listRead[index] = 1;
        }
        for ( size_t index = 0; index < kindCount; ++index )
        {
            if ( listRead[index] == 0 )
            {
                SW_LOG_ERROR_ID( "TextureImportConfig.KindMissing", "TextureImportConfig: 쓰임 '%#' 의 설정이 없습니다(kinds 는 모든 쓰임을 적는다).", getEnumName( static_cast<TextureKind>( index ) ) );
                return false;
            }
        }
        SW_LOG_INFO_ID( "TextureImportConfig.LoadedTextureImportConfigKinds", "TextureImportConfig 를 읽었습니다: 쓰임 %# 개.", kindCount );
        return true;
    }

    string_view TextureImportFormatTable::getName( TextureImportFormat format )
    {
        return DDSFormat::findRow( findFormatEntryInternal( format )._dxgiFormat )->_pName; // 번호가 표에 있음은 테스트 ImportFormatsAreInTheLoaderTable 이 본다
    }

    uint32 TextureImportFormatTable::getDXGIFormat( TextureImportFormat format, bool bSRGB )
    {
        const TextureImportFormatEntry& entry = findFormatEntryInternal( format );
        return bSRGB ? entry._srgbDXGIFormat : entry._dxgiFormat;
    }

    bool TextureImportFormatTable::hasSRGBPair( TextureImportFormat format )
    {
        const TextureImportFormatEntry& entry = findFormatEntryInternal( format );
        return entry._srgbDXGIFormat != entry._dxgiFormat;
    }

    TextureFormatUsage TextureImportFormatTable::getUsage( TextureImportFormat format )
    {
        switch ( format )
        {
            case TextureImportFormat::BC1:
            case TextureImportFormat::BC3:
            case TextureImportFormat::BC7:
                return TextureFormatUsage::Color;
            case TextureImportFormat::BC4:
                return TextureFormatUsage::Mask;
            case TextureImportFormat::BC5:
                return TextureFormatUsage::Normal;
            case TextureImportFormat::BC6H:
                return TextureFormatUsage::HDR;
            case TextureImportFormat::B8G8R8A8:
            case TextureImportFormat::R8G8B8A8:
            case TextureImportFormat::R16G16B16A16Float:
            case TextureImportFormat::R8:
                return TextureFormatUsage::Raw;
        }
        return TextureFormatUsage::Raw;
    }

    const TextureImportRule& TextureImportConfig::getKindRule( TextureKind kind ) const
    {
        const size_t index = static_cast<size_t>( kind );
        SW_ASSERT( index < _listKindRule.size() ); // 읽은 설정은 모든 쓰임을 든다(`readJSONString`)
        return _listKindRule[index];
    }

    TextureImportRuleMatch TextureImportConfig::resolveRule( string_view relativePath, const vector<AssetImportOverride>& listOverride ) const
    {
        TextureImportRuleMatch                   match{};
        StringBuilder<constant::buffer::kMax256> labelBuilder;
        labelBuilder.appendFormat( "TextureImportConfig override of '%#'", relativePath );
        const string_view    label = labelBuilder.view();
        JSONDocument         doc;
        const expected<void> built = AssetImportPathFilter::makeOverrideObject( listOverride, doc );
        if ( built.has_value() == false )
        {
            match._error = AssetImportPathFilter::describeOverrideError( label, built.error() );
            return match;
        }
        // 쓰임은 서술이 선언한다. 없거나 모르는 이름이면 파일 이름으로 짐작하지 않고 고를 쓰임을 적어 멈춘다.
        const JSONValue             kindValue = doc.getRoot().get( kKindKey );
        const optional<TextureKind> kind      = kindValue.isString() ? tryParseEnum<TextureKind>( kindValue.asString() ) : nullopt;
        if ( kind.has_value() == false || static_cast<size_t>( *kind ) >= _listKindRule.size() )
        {
            StringBuilder<constant::buffer::kMax512> errorBuilder;
            errorBuilder.appendFormat( "%#: .meta 가 텍스처 쓰임을 선언하지 않았거나 모르는 쓰임입니다. 임포트 예외 \"%#\" 에 다음 가운데 하나를 적습니다: %#", label, kKindKey, makeKindListInternal() );
            match._error = string( errorBuilder.view() );
            return match;
        }
        match._rule = getKindRule( *kind );
        if ( JSONFields::overlayProperties( doc.getRoot(), match._rule, label ) == false )
        {
            StringBuilder<constant::buffer::kMax512> errorBuilder;
            errorBuilder.appendFormat( "%#: an import override in the .meta is not a texture rule setting or its value cannot be read (see the error above).", label );
            match._error = string( errorBuilder.view() );
        }
        else if ( isSRGBWithoutPairInternal( match._rule ) )
        {
            StringBuilder<constant::buffer::kMax512> errorBuilder;
            errorBuilder.appendFormat( "%#: sRGB is true but format %# has no sRGB pair. Set \"sRGB\": false.", label, TextureImportFormatTable::getName( match._rule._format ) );
            match._error = string( errorBuilder.view() );
        }
        match._bMatched = match.hasError() == false;
        return match;
    }

    AbsolutePath TextureImportConfig::makeSharedSourcePath( const AbsolutePath& sourceDomainFolder, string_view group, string_view key, string_view extension )
    {
        // 공유 원본은 커밋하는 원본이라 원본 트리의 도메인 폴더(`Content_Raw/<x>/textures/_shared/…`)에 둔다(`AssetImportDigestUtil::SourceSite::makeSourceDomainFolder`).
        return sourceDomainFolder.join( TextureImporter::kImportFolder ).join( kSharedFolderName ).join( StringUtil::toLower( group ) ).join( key ).appendSuffix( extension );
    }

    bool TextureImportConfig::isSharedSource( string_view relativePath )
    {
        StringBuilder<constant::buffer::kMax256> normalizedBuilder;
        normalizedBuilder.appendFormat( "/%#", PathText::normalizeSeparators( relativePath ) );
        StringBuilder<constant::buffer::kMax64> marker;
        marker.appendFormat( "/%#/%#/", TextureImporter::kImportFolder, kSharedFolderName );
        return normalizedBuilder.view().find( marker.view() ) != string_view::npos;
    }
} // namespace sw::editor
