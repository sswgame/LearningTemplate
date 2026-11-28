#include "pch.h"

#include "Editor/Common/Asset/Texture/TextureImportConfig.h"

#include "Core/Container/pair.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Editor/Common/Asset/Texture/TextureImporter.h"

#include "Engine/Asset/AssetDatabase.h"
#include "Engine/Asset/Image/DDSFormat.h"
#include "Engine/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/JSON/JSONFields.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 형식 표의 한 줄입니다 — 임포터가 써 내는 DXGI 번호와 sRGB 짝입니다. 이름(로그 · 규칙 파일의 `format`)은 로더 표(`DDSFormat::kArrFormatRow`)가 가진다.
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

        /** @brief 임포터가 써 내는 번호가 모두 로더 표에 있는지입니다 — 없으면 낸 DDS 를 로더가 읽지 못하고 형식 이름도 없다. */
        constexpr bool isEveryImportFormatListed()
        {
            for ( const TextureImportFormatEntry& entry : kArrTextureImportFormatEntry )
            {
                if ( DDSFormat::findRow( entry._dxgiFormat ) == nullptr || DDSFormat::findRow( entry._srgbDXGIFormat ) == nullptr )
                    return false;
            }
            return true;
        }
        static_assert( isEveryImportFormatListed(), "an import format writes a DXGI number that DDSFormat::kArrFormatRow does not list" );

        /**
         * @brief 형식마다 sRGB 번호가 로더 표에서 그 선형 형식의 sRGB 짝으로 읽히는지입니다. 번호가 하나뿐인 형식은 RHIFormat 에도 짝이 없어야 한다.
         * @details 규칙 검증(`hasSRGBPair`)과 런타임 샘플링이 같은 짝을 보게 한다. 한쪽에만 짝을 더하면 컴파일이 멈춘다.
         */
        constexpr bool isEverySRGBNumberTheFormatPair()
        {
            for ( const TextureImportFormatEntry& entry : kArrTextureImportFormatEntry )
            {
                const RHIFormat linear = DDSFormat::findRow( entry._dxgiFormat )->_format;
                const RHIFormat srgb   = DDSFormat::findRow( entry._srgbDXGIFormat )->_format;
                if ( entry._srgbDXGIFormat == entry._dxgiFormat )
                {
                    if ( RHIFormatInfoTable::find( linear )._colorSpacePair != RHIFormat::Unknown )
                        return false;
                }
                else if ( RHIFormatInfo::isSRGB( linear ) || RHIFormatInfo::isSRGB( srgb ) == false || RHIFormatInfo::toLinear( srgb ) != linear )
                    return false;
            }
            return true;
        }
        static_assert( isEverySRGBNumberTheFormatPair(), "an import format's sRGB DXGI number must load as the sRGB pair of its linear RHIFormat" );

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

    } // namespace

    TextureImportConfig::TextureImportConfig()
        : _mapPreset{}
        , _listRule{}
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
        return loadFromJSONString( text );
    }

    bool TextureImportConfig::loadFromJSONString( string_view jsonString )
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

        _mapPreset.clear();
        _listRule.clear();
        if ( JSONFields::hasOnlyKnownKeys( root, { "presets", "rules" }, "TextureImportConfig" ) == false )
            return false;

        // 1) 프리셋 파싱
        const JSONValue presetsVal = root.get( "presets" );
        if ( presetsVal.isObject() )
        {
            const vector<string> listName = presetsVal.getMemberNames();
            for ( const auto& name : listName )
            {
                const JSONValue   presetObj = presetsVal.get( name );
                TextureImportRule rule;
                rule._name = name;
                if ( applyInheritance( presetObj, rule ) == false )
                    return clearAndFail();
                rule._name = name; // 상속이 부모 이름을 덮어썼을 수 있다. 이 프리셋의 이름이 원본이다.
                fixed_string<constant::buffer::kMax256> presetLabel;
                formatstring( presetLabel.data(), presetLabel.capacity(), "TextureImportConfig preset '%#'", name );
                if ( JSONFields::readProperties( presetObj, rule, presetLabel ) == false )
                    return clearAndFail();
                _mapPreset[name] = rule;
            }
        }

        // 2) 규칙 파싱 — 객체 아닌 원소 · 모르는 키 · 모르는 swizzle · 없는 inherits 는 로드 오류다(객체 아닌 원소를 규칙으로 받으면
        //    무엇에나 맞는 규칙이 되어 뒤 규칙을 모두 가린다).
        const JSONValue rulesVal = root.get( "rules" );
        if ( rulesVal.isArray() )
        {
            const size_t count = rulesVal.size();
            for ( size_t index = 0; index < count; ++index )
            {
                const JSONValue                        ruleObj = rulesVal.at( index );
                TextureImportRule                      rule;
                fixed_string<constant::buffer::kMax64> sourceName;
                formatstring( sourceName.data(), sourceName.capacity(), "TextureImportConfig rule %#", index );
                if ( applyInheritance( ruleObj, rule ) == false || JSONFields::readProperties( ruleObj, rule, sourceName.view() ) == false )
                    return clearAndFail();
                if ( isSRGBWithoutPairInternal( rule ) )
                {
                    SW_LOG_ERROR_ID( "TextureImportConfig.SRGBWithoutPair", "%# ('%#'): sRGB is true but format %# has no sRGB pair. Set \"sRGB\": false.", sourceName.view(), rule._name,
                                     TextureImportFormatTable::getName( rule._format ) );
                    return clearAndFail();
                }
                _listRule.push_back( rule );
            }
        }

        // 한 파일 예외는 그 에셋의 서술에 든다 — 규칙 파일에 두면 옮기거나 이름을 바꿀 때 조용히 빗나간다.
        if ( AssetImportRuleUtil::rejectSingleFilePatterns( _listRule, "TextureImportConfig" ) == false )
            return clearAndFail();

        SW_LOG_INFO_ID( "TextureImportConfig.LoadedTextureImportConfigPresetsRules", "Loaded TextureImportConfig: %# presets, %# rules.", _mapPreset.size(), _listRule.size() );

        // 조건 없는 규칙은 나머지를 받는 규칙이라 맨 끝에 하나만 둔다. 중간에 있으면 순서가 뜻을 갖는 설정으로 읽히므로 오류로 멈춘다 — 그 위치를 이름으로 짚어 준다.
        const optional<uint32> misplacedIndex = findShadowingRuleIndex();
        if ( misplacedIndex.has_value() )
        {
            const TextureImportRule& misplacedRule = _listRule[*misplacedIndex];
            SW_LOG_ERROR_ID( "TextureImportConfig.TextureImportConfigRuleNoCondition", "TextureImportConfig: rule #%# ('%#') has no condition, so it takes every path no other rule matches. "
                                                                                       "Put the unconditional rule at the very end of the list, once.",
                             *misplacedIndex, misplacedRule._name.empty() ? "(unnamed)" : misplacedRule._name.c_str() );
            return clearAndFail();
        }

        return true;
    }

    bool TextureImportConfig::clearAndFail()
    {
        _mapPreset.clear();
        _listRule.clear();
        return false;
    }

    bool TextureImportConfig::applyInheritance( const sw::JSONValue& jsonValue, TextureImportRule& inoutRule ) const
    {
        if ( jsonValue.isObject() == false || jsonValue.has( "inherits" ) == false )
            return true;

        const string inheritName = jsonValue.get( "inherits" ).asString();
        const auto   itParent    = _mapPreset.find( inheritName );
        if ( itParent == _mapPreset.end() )
        {
            // 찾기는 그 시점까지 파싱된 프리셋만 본다 — 부모를 아래쪽에 적어도 여기로 온다.
            SW_LOG_ERROR_ID( "Texture.ImportPresetInheritsUnknown", "TextureImportConfig: inherits '%#' is not a preset defined above (typo, or the parent is written below)", inheritName.c_str() );
            return false;
        }

        inoutRule           = itParent->second;
        inoutRule._inherits = inheritName;
        return true;
    }

    string_view TextureImportFormatTable::getName( TextureImportFormat format )
    {
        return DDSFormat::findRow( findFormatEntryInternal( format )._dxgiFormat )->_pName; // 번호가 표에 있음은 위 static_assert 가 본다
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

    optional<uint32> TextureImportConfig::findShadowingRuleIndex() const
    {
        // 마지막 규칙은 캐치올이어도 정상이다. 그래서 하나 앞까지만 본다.
        return AssetImportRuleUtil::findMisplacedCatchAllIndex( _listRule );
    }

    TextureImportRuleMatch TextureImportConfig::findMatchingRule( string_view relativePath ) const
    {
        // 공유 원본은 폴더에 적힌 규칙으로 임포트한다 — 패턴은 모델 옆 자리로 이미 골랐다. 폴더의 규칙이 설정에서 사라졌으면 다른 규칙으로 읽지 않고 오류다.
        const string sharedRule = findSharedRuleName( relativePath );
        if ( sharedRule.empty() )
            return AssetImportRuleUtil::select( _listRule, relativePath, "TextureImportConfig" );
        TextureImportRuleMatch match{};
        if ( sharedRule == kSharedDefaultRuleName )
            return match;
        for ( const TextureImportRule& rule : _listRule )
        {
            if ( StringUtil::toLower( rule._name.c_str() ) == sharedRule )
            {
                match._rule     = rule;
                match._bMatched = true;
                return match;
            }
        }
        StringBuilder<constant::buffer::kMax512> errorBuilder;
        errorBuilder.appendFormat( "TextureImportConfig: shared source '%#' names rule '%#' which is not in the config. Import its model again.", relativePath, sharedRule );
        match._error = string( errorBuilder.view() );
        return match;
    }

    TextureImportRuleMatch TextureImportConfig::resolveRule( string_view relativePath, const vector<AssetImportOverride>& listOverride ) const
    {
        TextureImportRuleMatch match = findMatchingRule( relativePath );
        if ( match.hasError() || listOverride.empty() )
            return match;
        StringBuilder<constant::buffer::kMax256> labelBuilder;
        labelBuilder.appendFormat( "TextureImportConfig override of '%#'", relativePath );
        const string_view label = labelBuilder.view();
        JSONDocument      doc;
        if ( const expected<void> built = AssetImportRuleUtil::makeOverrideObject( listOverride, { "name", "filter", "inherits" }, doc ); built.has_value() == false )
        {
            match._error = AssetImportRuleUtil::describeOverrideError( label, built.error() );
            return match;
        }
        if ( JSONFields::readProperties( doc.getRoot(), match._rule, label ) == false )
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
        return match;
    }

    AbsolutePath TextureImportConfig::makeSharedSourcePath( const AbsolutePath& domainFolder, string_view ruleName, string_view key, string_view extension )
    {
        const string rule = ruleName.empty() ? string( kSharedDefaultRuleName ) : StringUtil::toLower( ruleName );
        return domainFolder.join( TextureImporter::kRawFolder ).join( kSharedFolderName ).join( rule ).join( key ).appendSuffix( extension );
    }

    string TextureImportConfig::makeSelectionText() const
    {
        StringBuilder<constant::buffer::kMax4096> text;
        for ( const TextureImportRule& rule : _listRule )
        {
            text.appendFormat( "rule=%#\n", rule._name );
            const pair<const utf8*, const vector<string>*> arrList[] = {
                {"includePattern", &rule._filter._listIncludePattern},
                {"excludePattern", &rule._filter._listExcludePattern},
                {   "includePath",    &rule._filter._listIncludePath},
                {   "excludePath",    &rule._filter._listExcludePath}
            };
            for ( const pair<const utf8*, const vector<string>*>& list : arrList )
            {
                for ( const string& value : *list.second )
                    text.appendFormat( "%#=%#\n", list.first, value );
            }
        }
        return string( text.view() );
    }

    string TextureImportConfig::findSharedRuleName( string_view relativePath )
    {
        StringBuilder<constant::buffer::kMax256> normalizedBuilder;
        normalizedBuilder.appendFormat( "/%#", PathText::normalizeSeparators( relativePath ) );
        const string_view                       normalized = normalizedBuilder.view();
        StringBuilder<constant::buffer::kMax64> marker;
        marker.appendFormat( "/textures_raw/%#/", kSharedFolderName );
        const size_t at = normalized.find( marker.view() );
        if ( at == string::npos )
            return {};
        const size_t begin = at + marker.size();
        const size_t end   = normalized.find( '/', begin );
        return end == string::npos ? string{} : string( normalized.substr( begin, end - begin ) );
    }
} // namespace sw::editor
