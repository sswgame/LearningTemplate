#include "pch.h"

#include "Engine/Rendering/Graphics/Texture/TextureFormatFamily.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Cook/AssetCompanionRule.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/System/Config/EngineConfig.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct TextureFormatFamilyInternal
        {
            static constexpr string_view kDDSExtension = ".dds";

            struct FamilyVariant
            {
                string_view _family; ///< 표(`EngineConfig.json` `_mapFamily`)의 묶음 이름
                string_view _suffix; ///< 쿠킹 변형의 파일 접미사. 비면 임포트한 DDS 자체가 이 묶음이다
            };

            /**
             * @brief 묶음마다 쿠킹 변형 접미사입니다. 곁 파일 등록(`AssetCompanionRule`, 정적 등록)과 "이미 변형인가" 판정, 표 풀기가 이 목록 하나를 읽는다.
             * @details 곁 파일 규칙은 설정을 읽기 전에 등록되므로 접미사는 표가 아니라 코드가 정한다. Godot 도 형식 접미사(`.s3tc.ctex` · `.etc2.ctex`)를 엔진 코드에 둔다.
             */
            static constexpr FamilyVariant kArrFamilyVariant[] = {
                {  "BC",      ""},
                {"ASTC", ".astc"},
                {"ETC2", ".etc2"}
            };

            /** @brief 이름이 @p name 인 묶음 @p settings 를 형식 이름까지 풉니다. 모르는 이름이면 오류를 남기고 false 입니다. */
            [[nodiscard]] static bool tryResolveFamily( const string& name, const TextureFormatFamilySettings& settings, TextureFormatFamily& outFamily )
            {
                const optional<size_t> variantIndex = VectorUtil::findIndexBy<&FamilyVariant::_family>( kArrFamilyVariant, string_view{ name } );
                if ( variantIndex.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "TextureFormats.NoVariantSuffix", "텍스처 형식 묶음 '%#' 의 변형 접미사가 코드 표(TextureFormatFamily kArrFamilyVariant)에 없다", name );
                    return false;
                }
                const auto resolveFormat = [&]( const string& formatName, RHIFormat& outFormat )
                {
                    if ( const optional<RHIFormat> format = EnumNameCache::tryParseEnum<RHIFormat>( formatName ) )
                    {
                        // 묶음은 선형 형식만 적는다. sRGB 는 텍스처마다 임포트 규칙이 정해 쿠킹이 짝으로 바꾼다.
                        if ( RHIFormatInfo::isSRGB( *format ) )
                        {
                            SW_LOG_ERROR_ID( "TextureFormats.SRGBFormat", "Texture format family '%#' names sRGB format '%#' - name the linear format; each texture's import rule picks sRGB", name, formatName );
                            return false;
                        }
                        outFormat = *format;
                        return true;
                    }
                    SW_LOG_ERROR_ID( "TextureFormats.UnknownFormat", "Texture format family '%#' names format '%#' which RHIFormat does not have", name, formatName );
                    return false;
                };
                outFamily._name   = name;
                outFamily._suffix = string{ kArrFamilyVariant[*variantIndex]._suffix };
                return resolveFormat( settings._color, outFamily._color ) && resolveFormat( settings._normal, outFamily._normal ) && resolveFormat( settings._mask, outFamily._mask ) &&
                       resolveFormat( settings._hdr, outFamily._hdr );
            }

            /** @brief @p assetID 가 쿠킹 변형(`a.astc.dds`)의 이름인지입니다. */
            [[nodiscard]] static bool isVariantPath( string_view assetID )
            {
                const string_view stem = assetID.substr( 0, assetID.size() - MathUtil::min( assetID.size(), kDDSExtension.size() ) );
                for ( const FamilyVariant& variant : kArrFamilyVariant )
                {
                    if ( variant._suffix.empty() == false && StringUtil::endsWith( stem, variant._suffix ) )
                        return true;
                }
                return false;
            }

            /** @brief 형식 변형 `kArrFamilyVariant[VariantIndex]` 의 곁 파일 경로입니다. 변형 자신의 곁 파일은 없습니다(`a.astc.dds` 에서 다시 따라가지 않는다). */
            template <size_t VariantIndex>
            static string makeVariantCompanion( string_view assetID )
            {
                static_assert( VariantIndex < SW_COUNT_OF( kArrFamilyVariant ) && kArrFamilyVariant[VariantIndex]._suffix.empty() == false, "variant index must name a suffixed family" );
                if ( isVariantPath( assetID ) )
                    return {};
                return TextureFormatFamily::makeVariantPath( assetID, kArrFamilyVariant[VariantIndex]._suffix );
            }
        };
    } // namespace

    RHIFormat TextureFormatFamily::getFormat( TextureFormatUsage usage ) const
    {
        switch ( usage )
        {
            case TextureFormatUsage::Color:
                return _color;
            case TextureFormatUsage::Normal:
                return _normal;
            case TextureFormatUsage::Mask:
                return _mask;
            case TextureFormatUsage::HDR:
                return _hdr;
            case TextureFormatUsage::Raw:
                return RHIFormat::Unknown;
        }
        return RHIFormat::Unknown;
    }

    bool TextureFormatFamily::tryResolveTarget( const TextureFormatSettings& settings, string_view targetName, vector<TextureFormatFamily>& outListFamily )
    {
        outListFamily.clear();
        const auto targetIter = settings._mapTarget.find( targetName );
        if ( targetIter == settings._mapTarget.end() || targetIter->second._listFamily.empty() )
        {
            SW_LOG_ERROR_ID( "TextureFormats.UnknownTarget", "Texture format target '%#' is not in the table or lists no family", targetName );
            return false;
        }
        for ( const string& familyName : targetIter->second._listFamily )
        {
            const auto          familyIter = settings._mapFamily.find( familyName );
            const bool          bKnown     = familyIter != settings._mapFamily.end();
            TextureFormatFamily resolved;
            if ( bKnown == false )
                SW_LOG_ERROR_ID( "TextureFormats.UnknownFamily", "Texture format target '%#' lists family '%#' which the table does not have", targetName, familyName );
            if ( bKnown == false || TextureFormatFamilyInternal::tryResolveFamily( familyName, familyIter->second, resolved ) == false )
            {
                outListFamily.clear();
                return false;
            }
            outListFamily.push_back( std::move( resolved ) );
        }
        return true;
    }

    string TextureFormatFamily::findPlatformTarget( const TextureFormatSettings& settings, string_view platformName )
    {
        string targetName;
        uint32 matchCount{ 0 };
        for ( const auto& target : settings._mapTarget )
        {
            for ( const string& platform : target.second._listPlatform )
            {
                // 표는 `Android`, 쿠킹의 `--cook-platform` · 에셋 태그는 `android` 로 적는다.
                if ( StringUtil::equals( platform, platformName, TextCase::IgnoreCase ) == false )
                    continue;
                targetName = target.first;
                ++matchCount;
            }
        }
        if ( matchCount != 1 )
        {
            SW_LOG_ERROR_ID( "TextureFormats.PlatformTarget", "Platform '%#' is listed by %# texture format targets - exactly one target must list it (_listPlatform)", platformName, matchCount );
            return {};
        }
        return targetName;
    }

    bool TextureFormatFamily::tryResolveCookFamilies( const TextureFormatSettings& settings, vector<TextureFormatFamily>& outListFamily )
    {
        outListFamily.clear();
        for ( const auto& target : settings._mapTarget )
        {
            vector<TextureFormatFamily> listTargetFamily;
            if ( tryResolveTarget( settings, target.first, listTargetFamily ) == false )
            {
                outListFamily.clear();
                return false; // 까닭은 resolveTarget 이 남겼다
            }
            for ( TextureFormatFamily& family : listTargetFamily )
            {
                if ( family._suffix.empty() == false && VectorUtil::containsBy<&TextureFormatFamily::_name>( outListFamily, family._name ) == false )
                    outListFamily.push_back( std::move( family ) );
            }
        }
        return true;
    }

    bool TextureFormatFamily::tryResolveEngineCookFamilies( vector<TextureFormatFamily>& outListFamily )
    {
        outListFamily.clear();
        const EngineConfig* const pConfig = engine::EngineScopeUtil::findSubsystem<EngineConfig>();
        if ( pConfig == nullptr )
        {
            SW_LOG_ERROR_ID( "TextureFormats.NoEngineConfig", "The engine config (texture format table) is not bound - the cook families cannot be listed" );
            return false;
        }
        return tryResolveCookFamilies( pConfig->_textureFormats, outListFamily );
    }

    bool TextureFormatFamily::tryPlanPlatformPack( const TextureFormatSettings& settings, string_view platformName, const unordered_set<string>& uniqueAssetID, const unordered_set<string>& uniquePlatformFile,
                                                   TexturePackPlan& outPlan )
    {
        outPlan                                = TexturePackPlan{};
        const string                targetName = findPlatformTarget( settings, platformName );
        vector<TextureFormatFamily> listFamily;
        if ( targetName.empty() || tryResolveTarget( settings, targetName, listFamily ) == false )
            return false; // 까닭은 위에서 남겼다
        // 변형은 기본 파일에서 구웠다. 전용 파일이 덮은 원본의 변형을 실으면 실행이 전용 파일 대신 그것을 고른다.
        for ( const string& assetID : uniquePlatformFile )
        {
            if ( StringUtil::endsWith( assetID, TextureFormatFamilyInternal::kDDSExtension ) == false )
                continue;
            if ( TextureFormatFamilyInternal::isVariantPath( assetID ) )
            {
                SW_LOG_ERROR_ID( "TextureFormats.PlatformFileIsVariant", "플랫폼 '%#' 의 전용 파일이 쿠킹 변형 '%#' 을 덮습니다. 변형 대신 원본 `.dds` 를 덮으세요", platformName, assetID );
                return false;
            }
            for ( const TextureFormatFamilyInternal::FamilyVariant& variant : TextureFormatFamilyInternal::kArrFamilyVariant )
            {
                string path = makeVariantPath( assetID, variant._suffix );
                if ( variant._suffix.empty() == false && ContainerUtil::contains( uniqueAssetID, path ) )
                    outPlan._listDropped.push_back( std::move( path ) );
            }
        }
        VectorUtil::sort( outPlan._listDropped );
        // 임포트한 DDS 묶음(접미사 없음)을 쓰는 대상(데스크톱 · 웹)의 팩은 그대로다.
        const bool bReadsImportedDDS = VectorUtil::findIf( listFamily, []( const TextureFormatFamily& family )
        { return family._suffix.empty(); } ) != nullptr;
        if ( bReadsImportedDDS )
            return true;
        for ( const string& assetID : uniqueAssetID )
        {
            const bool bSourceDDS = StringUtil::endsWith( assetID, TextureFormatFamilyInternal::kDDSExtension ) && TextureFormatFamilyInternal::isVariantPath( assetID ) == false;
            if ( bSourceDDS == false || ContainerUtil::contains( uniquePlatformFile, assetID ) )
                continue;
            // 대상 묶음의 변형이 하나라도 없으면 그 장치는 원본을 읽으므로 원본을 그대로 둔다.
            const bool bAllTargetVariants = VectorUtil::allOf( listFamily, [&]( const TextureFormatFamily& family )
            { return ContainerUtil::contains( uniqueAssetID, makeVariantPath( assetID, family._suffix ) ); } );
            if ( bAllTargetVariants )
            {
                outPlan._mapSlotSuffix.emplace( assetID, listFamily.front()._suffix );
                outPlan._listDropped.push_back( makeVariantPath( assetID, listFamily.front()._suffix ) );
            }
            for ( const TextureFormatFamilyInternal::FamilyVariant& variant : TextureFormatFamilyInternal::kArrFamilyVariant )
            {
                const bool bInTarget = VectorUtil::findIf( listFamily, [&variant]( const TextureFormatFamily& family )
                { return string_view{ family._suffix } == variant._suffix; } ) != nullptr;
                if ( variant._suffix.empty() || bInTarget )
                    continue;
                string path = makeVariantPath( assetID, variant._suffix );
                if ( ContainerUtil::contains( uniqueAssetID, path ) )
                    outPlan._listDropped.push_back( std::move( path ) ); // 대상 밖 묶음의 변형은 실행이 고르지 않는다
            }
        }
        VectorUtil::sort( outPlan._listDropped );
        return true;
    }

    const TextureFormatFamily* TextureFormatFamily::selectFamily( const vector<TextureFormatFamily>& listFamily, const IRHIDevice& device )
    {
        for ( const TextureFormatFamily& family : listFamily )
        {
            // 색 형식은 sRGB 규칙의 텍스처가 sRGB 짝으로 굽힌다. 짝을 못 읽는 장치에서 이 묶음을 고르면 그 텍스처만 만들지 못한다.
            const optional<RHIFormat> srgbColor   = RHIFormatInfo::toSRGB( family._color );
            const bool                bColorReady = device.supportsTextureFormat( family._color ) && ( srgbColor.has_value() == false || device.supportsTextureFormat( *srgbColor ) );
            const bool                bSupported  = bColorReady && device.supportsTextureFormat( family._normal ) && device.supportsTextureFormat( family._mask ) && device.supportsTextureFormat( family._hdr );
            if ( bSupported )
                return &family;
        }
        return nullptr;
    }

    string TextureFormatFamily::selectVariantSuffix( const IRHIDevice& device )
    {
        const EngineConfig* const pConfig = engine::EngineScopeUtil::findSubsystem<EngineConfig>();
        if ( pConfig == nullptr )
            return {};
        const TextureFormatSettings& settings   = pConfig->_textureFormats;
        const string                 targetName = findPlatformTarget( settings, build::kPlatformName );
        vector<TextureFormatFamily>  listFamily;
        if ( targetName.empty() || tryResolveTarget( settings, targetName, listFamily ) == false )
            return {}; // 까닭은 위에서 남겼다
        const TextureFormatFamily* const pFamily = selectFamily( listFamily, device );
        if ( pFamily == nullptr )
        {
            SW_LOG_ERROR_ID( "TextureFormats.NoSupportedFamily", "This device supports no texture format family of target '%#'", targetName );
            return {};
        }
        SW_LOG_INFO_ID( "TextureFormats.FamilySelected", "Texture format family '%#' selected for target '%#'", pFamily->_name, targetName );
        return pFamily->_suffix;
    }

    string TextureFormatFamily::makeVariantPath( string_view ddsPath, string_view suffix )
    {
        if ( StringUtil::endsWith( ddsPath, TextureFormatFamilyInternal::kDDSExtension ) == false )
            return {};
        StringBuilder<constant::buffer::kMax256> path;
        path.appendFormat( "%#%#%#", ddsPath.substr( 0, ddsPath.size() - TextureFormatFamilyInternal::kDDSExtension.size() ), suffix, TextureFormatFamilyInternal::kDDSExtension );
        return path.toString();
    }

    // 쿠킹 변형은 칸이 아니라 이름 규칙으로 찾는다. 원본 DDS 가 쓰이면 곁에 있는 변형을 함께 담는다(접미사가 있는 묶음마다 하나).
    SW_STATIC_REGISTRATION( AssetCompanionRule, TextureFormatASTC, "TextureFormatASTC", &TextureFormatFamilyInternal::makeVariantCompanion<1> );
    SW_STATIC_REGISTRATION( AssetCompanionRule, TextureFormatETC2, "TextureFormatETC2", &TextureFormatFamilyInternal::makeVariantCompanion<2> );
} // namespace sw
