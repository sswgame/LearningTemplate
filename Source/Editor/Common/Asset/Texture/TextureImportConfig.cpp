#include "pch.h"

#include "Editor/Common/Asset/Texture/TextureImportConfig.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/Container/map.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Asset/AssetImportPipeline.h"
#include "Editor/Common/Asset/Texture/RawImageData.h"
#include "Editor/Common/Asset/Texture/TextureImporter.h"

#include "Engine/Data/Asset/Image/DDSFormat.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"

#include "Foundation/Reflection/EnumInfo.h"
#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief TextureImportConfig.json 의 뿌리입니다. */
    REFLECT()
    struct TextureImportConfigFile
    {
        REFLECT_BODY();

        PROPERTY( Name = "kinds", Required )
        map<TextureKind, TextureKindRule> _mapKind{};
    };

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
            TextureFormatUsage  _usage;
        };
        static constexpr TextureImportFormatEntry kArrTextureImportFormatEntry[] = {
            {              TextureImportFormat::BC1, 71, 72,  TextureFormatUsage::Color},
            {              TextureImportFormat::BC3, 77, 78,  TextureFormatUsage::Color},
            {              TextureImportFormat::BC4, 80, 80,   TextureFormatUsage::Mask},
            {              TextureImportFormat::BC5, 83, 83, TextureFormatUsage::Normal},
            {             TextureImportFormat::BC6H, 95, 95,    TextureFormatUsage::HDR},
            {              TextureImportFormat::BC7, 98, 99,  TextureFormatUsage::Color},
            {         TextureImportFormat::B8G8R8A8, 87, 91,    TextureFormatUsage::Raw},
            {         TextureImportFormat::R8G8B8A8, 28, 29,    TextureFormatUsage::Raw},
            {TextureImportFormat::R16G16B16A16Float, 10, 10,    TextureFormatUsage::Raw},
            {               TextureImportFormat::R8, 61, 61,    TextureFormatUsage::Raw},
        };

        /** @brief 규칙 @p rule 이 sRGB 로 읽는데 형식에 sRGB 짝이 없으면 그 오류 글이고, 아니면 빈 글입니다. 그런 규칙은 읽기 오류다(선형으로 조용히 굽지 않는다). */
        [[nodiscard]] string makeSRGBWithoutPairErrorInternal( string_view label, const TextureImportRule& rule )
        {
            string error;
            if ( rule._bSRGB == SW_TRUE && TextureImportFormatTable::hasSRGBPair( rule._format ) == false )
                StringBuilder<>::appendFormatTo( error, "%#: sRGB is true but format %# has no sRGB pair. Set \"sRGB\": false.", label, TextureImportFormatTable::getName( rule._format ) );
            return error;
        }

        /** @brief @p format 의 표 줄입니다. 표는 열거자를 모두 담는다. */
        [[nodiscard]] const TextureImportFormatEntry& findFormatEntryInternal( TextureImportFormat format )
        {
            const TextureImportFormatEntry* pEntry = VectorUtil::findBy<&TextureImportFormatEntry::_format>( kArrTextureImportFormatEntry, format );
            SW_ASSERT( pEntry != nullptr ); // 표는 열거자를 모두 담는다
            return pEntry != nullptr ? *pEntry : kArrTextureImportFormatEntry[0];
        }

        /** @brief 고를 수 있는 쓰임 이름을 쉼표로 이은 글입니다(오류 글에 싣는다). */
        [[nodiscard]] string makeKindListInternal()
        {
            string                text;
            const EnumInfo* const pKindInfo = findEnumInfo<TextureKind>();
            if ( pKindInfo == nullptr )
                return text;
            StringUtil::appendJoined( text, pKindInfo->_listEnumerator, ", ", []( const EnumeratorInfo& enumerator )
            { return enumerator._name.c_str(); } );
            return text;
        }
    } // namespace

    bool TextureImportRule::isMismatchedContent( ImageContentKind content ) const
    {
        switch ( _kind )
        {
            case TextureKind::Normal:
                return content == ImageContentKind::Other;
            case TextureKind::Color:
            case TextureKind::ORM:
            case TextureKind::Roughness:
                return content == ImageContentKind::NormalMap;
            case TextureKind::HDR:
            case TextureKind::UI:
            case TextureKind::LUT:
            case TextureKind::PixelArt:
            case TextureKind::Data:
                return false;
        }
        return false;
    }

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
        return load( text );
    }

    bool TextureImportConfig::load( string_view text )
    {
        return StagedRead::into( *this, [text]( TextureImportConfig& staged )
        { return staged.readKinds( text ); } );
    }

    bool TextureImportConfig::readKinds( string_view text )
    {
        // 모르는 쓰임 이름 · 키 · 값은 칸 읽기가 이름과 함께 거절한다.
        const auto [file, bRead] = JSONFields::readText<TextureImportConfigFile>( text, "TextureImportConfig" );
        if ( bRead == false )
            return false;
        const EnumInfo* const pKindInfo = findEnumInfo<TextureKind>();
        SW_ASSERT( pKindInfo != nullptr ); // `kinds` 의 키를 이 열거로 읽었다
        // 빠진 쓰임을 기본값으로 구우면 결과가 말없이 바뀐다.
        const size_t kindCount = pKindInfo->_listEnumerator.size();
        _listKindRule.reserve( kindCount );
        for ( size_t index = 0; index < kindCount; ++index )
        {
            const TextureKind kind  = static_cast<TextureKind>( index );
            const auto        found = file._mapKind.find( kind );
            if ( found == file._mapKind.end() )
            {
                SW_LOG_ERROR_ID( "TextureImportConfig.KindMissing", "TextureImportConfig: 쓰임 '%#' 의 설정이 없습니다(kinds 는 모든 쓰임을 적는다).", getEnumName( kind ) );
                return false;
            }
            TextureImportRule rule;
            static_cast<TextureKindRule&>( rule ) = found->second;
            rule._kind                            = kind;
            StringBuilder<constant::buffer::kMax128> label;
            label.appendFormat( "TextureImportConfig kind '%#'", getEnumName( kind ) );
            const string srgbError = makeSRGBWithoutPairErrorInternal( label.view(), rule );
            if ( srgbError.empty() == false )
            {
                SW_LOG_ERROR_ID( "TextureImportConfig.SRGBWithoutPair", "%#", srgbError );
                return false;
            }
            _listKindRule.push_back( std::move( rule ) );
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
        return findFormatEntryInternal( format )._usage;
    }

    const TextureImportRule& TextureImportConfig::getKindRule( TextureKind kind ) const
    {
        const size_t index = static_cast<size_t>( kind );
        SW_ASSERT( index < _listKindRule.size() ); // 읽은 설정은 모든 쓰임을 든다(`readKinds`)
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
            StringBuilder<>::appendFormatTo( match._error, "%#: .meta 가 텍스처 쓰임을 선언하지 않았거나 모르는 쓰임입니다. 임포트 예외 \"%#\" 에 다음 가운데 하나를 적습니다: %#", label, kKindKey, makeKindListInternal() );
            return match;
        }
        match._rule = getKindRule( *kind );
        if ( JSONFields::overlayProperties( doc.getRoot(), match._rule, label ) == false )
            StringBuilder<>::appendFormatTo( match._error, "%#: an import override in the .meta is not a texture rule setting or its value cannot be read (see the error above).", label );
        else
            match._error = makeSRGBWithoutPairErrorInternal( label, match._rule );
        match._bMatched = match.hasError() == false;
        return match;
    }

    AbsolutePath TextureImportConfig::makeSharedSourcePath( const AbsolutePath& sourceDomainFolder, string_view group, string_view key, string_view extension )
    {
        // 공유 원본은 커밋하는 원본이라 원본 트리의 도메인 폴더(`Content/<x>/raw/textures/extracted/…`)에 둔다(`AssetImportPipeline::AssetSourcePath::makeSourceDomainFolder`).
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

#include "TextureImportConfig.cpp.gen.inl"
