#include "pch.h"

#include "Engine/Text/FontSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/DevCallTable.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetHandle.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Asset/PackEngineSettingsSubsystem.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/IGameplayReadListener.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/SystemFontLocator.h"
#include "Engine/Text/TextItemizer.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct FontSubsystemInternal
        {
            /**
             * @brief 캐시 맵의 키를 원문으로 짓는 구분자입니다. 이름 · 경로에 나올 수 없는 제어 문자입니다.
             * @details 맵 키를 64 비트 해시 하나로 두면 두 키가 부딪힐 때 다른 패밀리 · 파일의 면을 조용히 돌려준다. 원문 문자열을 키로 두면 부딪혀도 값 비교로 갈린다.
             */
            static constexpr utf8 kKeySeparator = '\x1F';

            /** @brief (패밀리, 굵기, 기울기) 키입니다. 패밀리 이름은 대소문자를 무시합니다. */
            static string makeFamilyFaceKey( string_view family, FontWeight weight, FontSlant slant )
            {
                StringBuilder<constant::buffer::kMax128> key;
                key.appendFormat( "%#%#%#%#%#", StringUtil::toLower( family ), kKeySeparator, static_cast<uint32>( weight ), kKeySeparator, static_cast<uint32>( slant ) );
                return key.toString();
            }

            /** @brief (문화권, 패밀리 면) 연쇄 키입니다. */
            static string makeChainKey( string_view culture, string_view familyFaceKey )
            {
                StringBuilder<constant::buffer::kMax128> key;
                key.appendFormat( "%#%#%#", StringUtil::toLower( culture ), kKeySeparator, familyFaceKey );
                return key.toString();
            }

            /** @brief (소문자 경로, 면 번호) 키입니다. */
            static string makeFileKey( string_view lowerPath, uint32 faceIndex )
            {
                StringBuilder<constant::buffer::kMax512> key;
                key.appendFormat( "%#%#%#", lowerPath, kKeySeparator, faceIndex );
                return key.toString();
            }

            /**
             * @brief 글꼴 파일 하나를 @p outSource 에 둡니다. 에셋은 힙에 읽고 시스템 글꼴은 비춥니다.
             * @details 부르는 쪽은 워커의 읽기 태스크이거나 기동 · 쿠킹의 부른 스레드다.
             */
            [[nodiscard]] static bool readFontFile( const AssetID& assetID, bool bAssetPath, FontFaceBytes& outSource )
            {
                if ( bAssetPath )
                    return AssetIO::readBinaryAsset( assetID, ByteRange::whole(), outSource._bytes );
                // 시스템 글꼴은 면이 사는 동안(프로세스 끝까지) 쥔다. CJK 하나가 13 MB 라 힙에 읽으면 굵기마다 UI 예산을 먹는다 — 비춘다.
                SW_DEV_CALL( _gameplayRead, onSyncReadStarted() ); // `AssetIO` 를 지나지 않는 읽기라 플레이 중 동기 읽기 기록에는 여기서 알린다
                expected<MappedFile> mapped = MappedFile::open( FileUtil::toDiskPath( assetID.str() ) );
                SW_DEV_CALL( _gameplayRead, onSyncReadFinished( assetID.str() ) );
                if ( mapped.has_value() == false )
                    return false;
                outSource._mappedFile = std::move( *mapped );
                return true;
            }

            /** @brief 한 번만 남기는 경고의 키(패밀리 이름, 대소문자 무시)입니다. 원문이라 부딪혀 다른 경고를 삼키지 않는다. */
            static string makeFamilyWarningKey( string_view family )
            {
                StringBuilder<constant::buffer::kMax128> key;
                key.appendFormat( "family%#%#", kKeySeparator, StringUtil::toLower( family ) );
                return key.toString();
            }

            /** @brief 한 번만 남기는 경고의 키(글리프 없는 코드 포인트)입니다. */
            static string makeCodepointWarningKey( uint32 codepoint )
            {
                StringBuilder<constant::buffer::kMax32> key;
                key.appendFormat( "codepoint%#%#", kKeySeparator, codepoint );
                return key.toString();
            }

            /** @brief 굵기 차이입니다(무게 짝짓기에서 작은 쪽이 이기고, 같으면 무거운 쪽이 이깁니다). */
            static uint32 computeWeightDistance( FontWeight requested, FontWeight candidate )
            {
                const int32 difference = static_cast<int32>( requested ) - static_cast<int32>( candidate );
                return static_cast<uint32>( difference < 0 ? -difference : difference );
            }

            /** @brief 요청은 굵은데(SemiBold 이상) 고른 면은 그렇지 않은지(Medium 이하) 판정합니다. 이 경우 가짜 굵게를 씁니다. */
            static bool needsFauxBold( FontWeight requested, FontWeight chosen )
            {
                return static_cast<uint16>( requested ) >= static_cast<uint16>( FontWeight::SemiBold ) &&
                       static_cast<uint16>( chosen ) <= static_cast<uint16>( FontWeight::Medium );
            }

            /** @brief 대체 패밀리가 채울 수 있는 칸 수입니다. 마지막 칸은 기본 패밀리 몫이라 대체 목록이 길어도 사슬 끝에 기본 패밀리가 남는다. */
            static constexpr uint32 kFallbackFaceCapacity = FontFallbackChain::kMaxFaceCount - 1;

            /** @brief 사슬 끝에 면과 그 면의 가짜 굵게 · 기울임을 더합니다(겹치거나 무효면 건너뛴다). @p capacity 칸이 차서 새 면을 버렸으면 true 입니다. */
            [[nodiscard]] static bool appendFace( FontFallbackChain& inoutChain, FontFaceID face, uint8 bFauxBold, uint8 bFauxItalic, uint32 capacity )
            {
                if ( face == kInvalidFontFaceID )
                    return false;
                for ( uint32 index = 0; index < inoutChain._faceCount; ++index )
                {
                    if ( inoutChain._arrFace[index] == face )
                        return false;
                }
                if ( inoutChain._faceCount >= capacity )
                    return true;
                inoutChain._arrFace[inoutChain._faceCount]       = face;
                inoutChain._arrFauxBold[inoutChain._faceCount]   = bFauxBold;
                inoutChain._arrFauxItalic[inoutChain._faceCount] = bFauxItalic;
                ++inoutChain._faceCount;
                return false;
            }
        };
    } // namespace

    FontSubsystem::FontSubsystem()
        : FontSubsystem( nullptr, nullptr )
    {
    }

    FontSubsystem::FontSubsystem( unique_ptr<IFontRasterizer> rasterizer, const LocalizationSubsystem* pLocalization )
        : _rasterizer{ rasterizer != nullptr ? std::move( rasterizer ) : IFontRasterizer::createDefault() }
        , _glyphCache{}
        , _catalog{}
        , _mapOpenedFamilyFace{}
        , _mapOpenedFile{}
        , _mapChain{}
        , _mapPendingFile{}
        , _mapMemoryFile{}
        , _warnedOnce{}
        , _systemFontLocator{}
        , _fontRevision{ 0 }
        , _bInitialized{ SW_FALSE }
        , _bOpeningStartupFonts{ SW_FALSE }
        , _pLocalization{ pLocalization }
    {
        if ( _rasterizer == nullptr )
            FatalFormat::reportFatalError( "the font service could not create its rasterizer - no text can be drawn" );
    }

    FontSubsystem::~FontSubsystem()
    {
        shutdown();
    }

    bool FontSubsystem::initialize( const AssetID& assetID )
    {
        FontCatalogDef catalog;
        if ( catalog.loadFromAsset( assetID ) == false )
            return false;
        return initializeFromCatalog( std::move( catalog ) );
    }

    bool FontSubsystem::initializeFromCatalog( FontCatalogDef catalog )
    {
        shutdown();
        if ( ValidationContext::validateAndReport( catalog, "font catalog" ) == false )
            return false;
        _catalog                     = std::move( catalog );
        _glyphCache                  = make_unique<GlyphCache>( *_rasterizer, _catalog._glyphField, GlyphAtlasLayout{ _catalog._glyphAtlasPageSize, _catalog._glyphAtlasMaxPageCount, _catalog._glyphRetainFrameCount } );
        uint8            bFauxBold   = SW_FALSE;
        uint8            bFauxItalic = SW_FALSE;
        const FontFaceID defaultFace = openFamilyFace( _catalog._defaultFamily, FontWeight::Regular, FontSlant::Upright, bFauxBold, bFauxItalic );
        if ( defaultFace == kInvalidFontFaceID )
        {
            SW_LOG_ERROR_ID( "FontSubsystem.DefaultFontFamilyCould", "[Text] The default font family '%#' could not be opened - no text can be drawn", _catalog._defaultFamily.c_str() );
            return false;
        }
        _bInitialized = SW_TRUE;
        return true;
    }

    span<const utf8* const> FontSubsystem::getSubsystemDependencies() const
    {
        // 카탈로그에 얹을 덮어쓰기 층은 팩 설정이 건다 — 먼저 읽으면 게임이 더한 패밀리가 빠진다.
        static constexpr const utf8* kArrDependency[] = { EngineDefaultAssetsSubsystem::kSubsystemName, AssetManager::kSubsystemName, PackEngineSettingsSubsystem::kSubsystemName };
        return kArrDependency;
    }

    SubsystemInitResult FontSubsystem::initializeSubsystem()
    {
        // 의존 서비스는 시작할 때 한 번 받는다(언리얼 `InitializeDependency`) — 연쇄를 고를 때마다 전역 표를 찾지 않는다. 문화권 표는 서비스 범위에 먼저 묶인다.
        _pLocalization = engine::EngineScopeUtil::findSubsystem<LocalizationSubsystem>();
        if ( initialize( AssetID{ engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._fontCatalog.get() } ) == false )
            return SubsystemInitResult::Failed;
        // 늘 쓰는 가족의 파일은 시작할 때 연다 — 굵기 · 가족을 처음 그리는 프레임이 대체 글꼴로 번쩍이지 않는다.
        for ( const FontFamilyDef& family : _catalog._listFamily )
        {
            if ( family._loadPolicy != FontLoadPolicy::Startup )
                continue;
            for ( const FontFaceDef& face : family._listFace )
            {
                (void)openFontFile( face._path.getAssetID(), face._faceIndex, true ); // 못 읽은 까닭은 여는 쪽이 남긴다
            }
        }
        // 모든 글이 거치는 대체 사슬(지금 문화권 + 전역 대체)의 시스템 글꼴도 지금 연다 — 쓸 때 열면 글자를 처음 재는 프레임의 레이아웃이 큰 CJK 파일 여럿을 비추고 파싱했다.
        // 시스템 가족의 파일은 일반 · 굵은 면 둘뿐이라 두 굵기면 모두다. 그 밖의 시스템 파일(바꾼 언어의 가족 · 스타일이 이름으로 고른 가족)은 처음 고를 때 워커가 읽는다.
        _bOpeningStartupFonts = SW_TRUE;
        for ( const FontWeight weight : { FontWeight::Regular, FontWeight::Bold } )
        {
            FontDesc desc{};
            desc._weight = weight;
            (void)getOrCreateFallbackChain( desc );
        }
        _bOpeningStartupFonts = SW_FALSE;
        return SubsystemInitResult::Succeeded;
    }

    void FontSubsystem::shutdown()
    {
        _glyphCache.reset();
        for ( [[maybe_unused]] const auto& [key, face] : _mapOpenedFile )
        {
            _rasterizer->unloadFace( face );
        }
        _mapOpenedFamilyFace.clear();
        _mapOpenedFile.clear();
        _mapChain.clear();
        _mapPendingFile.clear();
        _warnedOnce.clear();
        _catalog      = FontCatalogDef{};
        _bInitialized = SW_FALSE;
    }

    string FontSubsystem::getCurrentLanguage() const
    {
        return _pLocalization != nullptr ? _pLocalization->getCurrentLanguage() : string{};
    }

    FontFallbackChain FontSubsystem::getOrCreateFallbackChain( const FontDesc& desc )
    {
        FontFallbackChain chain{};
        if ( _bInitialized == false )
            return chain;
        const string      culture  = getCurrentLanguage();
        const string_view family   = desc._family.empty() ? string_view{ _catalog._defaultFamily } : string_view{ desc._family };
        const string      chainKey = FontSubsystemInternal::makeChainKey( culture, FontSubsystemInternal::makeFamilyFaceKey( family, desc._weight, desc._slant ) );
        const auto        iter     = _mapChain.find( chainKey );
        if ( iter != _mapChain.end() )
        {
            chain = iter->second;
            return chain;
        }

        // 연쇄 · 연 면 · 글꼴 바이트는 글자를 처음 그린 쪽(게임 · 에디터)이 아니라 이 서비스의 용도로 센다.
        const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
        using Internal          = FontSubsystemInternal;
        uint32     droppedCount = 0;
        const auto appendFamily = [&]( string_view familyName, uint32 capacity )
        {
            uint8            bFauxBold   = SW_FALSE;
            uint8            bFauxItalic = SW_FALSE;
            const FontFaceID face        = openFamilyFace( familyName, desc._weight, desc._slant, bFauxBold, bFauxItalic );
            if ( Internal::appendFace( chain, face, bFauxBold, bFauxItalic, capacity ) )
                ++droppedCount;
        };
        const vector<string> listCultureFamily = _pLocalization != nullptr ? _pLocalization->getFontFallback() : vector<string>{};
        // 1) 고른 패밀리. 기본 패밀리를 문화권 목록이 적었으면 2) 가 그 자리에 넣는다 — 한자가 없는 기본 패밀리를 앞에 두면 일본어의 가나와 한자가 다른 글꼴로 갈린다.
        const bool bDefaultFamily   = StringUtil::equals( family, _catalog._defaultFamily, TextCase::IgnoreCase );
        const bool bCulturePlacesIt = bDefaultFamily && ContainerUtil::containsIf( listCultureFamily, [&family]( const string& cultureFamily )
        { return StringUtil::equals( cultureFamily, family, TextCase::IgnoreCase ); } );
        if ( bCulturePlacesIt == false )
            appendFamily( family, Internal::kFallbackFaceCapacity );
        // 2) 지금 문화권의 대체 패밀리들(문화권 테이블 `_listFont`).
        for ( const string& cultureFamily : listCultureFamily )
        {
            appendFamily( cultureFamily, Internal::kFallbackFaceCapacity );
        }
        // 3) 모든 문화권의 마지막 대체 패밀리 — 영어 UI 에서 한글 IME 를 넣어도 상자로 그리지 않는다(카탈로그 `_listGlobalFallbackFamily`).
        for ( const string& globalFallbackFamily : _catalog._listGlobalFallbackFamily )
        {
            appendFamily( globalFallbackFamily, Internal::kFallbackFaceCapacity );
        }
        // 4) 카탈로그 기본 패밀리: 항상 열리고(initialize 가 확인했다) 남겨 둔 마지막 칸에 들어간다.
        appendFamily( _catalog._defaultFamily, FontFallbackChain::kMaxFaceCount );
        // 칸이 모자라 버린 대체 가족은 그 글자가 상자로 그려질 때까지 드러나지 않는다 — 문화권마다 한 번 알린다
        if ( droppedCount > 0 && tryClaimWarning( Internal::makeChainKey( culture, "fallback-overflow" ) ) )
        {
            SW_LOG_WARNING_ID( "Text.FontFallbackOverflow",
                               "[Text] 문화권 '%#' 의 글꼴 대체 사슬이 %# 칸을 넘어 뒤쪽 가족 %# 개를 버렸다 - 문화권 표의 _listFont 나 카탈로그의 _listGlobalFallbackFamily 를 줄인다", culture.c_str(),
                               FontFallbackChain::kMaxFaceCount, droppedCount );
        }
        chain._bLoading = _mapPendingFile.empty() ? SW_FALSE : SW_TRUE;
        chain._language = culture; // 표의 키와 같은 문화권 — 적중한 조회도 이 값을 그대로 받는다
        _mapChain.emplace( chainKey, chain );
        return chain;
    }

    FontFaceID FontSubsystem::findFaceForCodepoint( const FontFallbackChain& chain, uint32 codepoint, uint32& outGlyphIndex, unordered_set<uint32>& inoutReportedMissing ) const
    {
        outGlyphIndex = IFontRasterizer::kNotdefGlyphIndex;
        if ( chain._faceCount == 0 )
            return kInvalidFontFaceID;
        for ( uint32 index = 0; index < chain._faceCount; ++index )
        {
            const optional<uint32> glyphIndex = _rasterizer->findGlyphIndex( chain._arrFace[index], codepoint );
            if ( glyphIndex.has_value() )
            {
                outGlyphIndex = *glyphIndex;
                return chain._arrFace[index];
            }
        }
        const bool bDrawnCodepoint = chain._bLoading == SW_FALSE && TextItemizer::isFormatControl( codepoint ) == false && TextItemizer::isLineTerminator( codepoint ) == false;
        const bool bFirstForCaller = bDrawnCodepoint && inoutReportedMissing.insert( codepoint ).second;
        if ( bFirstForCaller && tryClaimWarning( FontSubsystemInternal::makeCodepointWarningKey( codepoint ) ) )
        {
            SW_LOG_WARNING_ID( "Text.GlyphMissing", "[Text] No font in the fallback chain has a glyph for codepoint %# - it draws as a box (install a system font that covers it)",
                               codepoint );
        }
        return chain._arrFace[0];
    }

    void FontSubsystem::invalidateFallbackChains()
    {
        _mapChain.clear();
    }

    FontFaceID FontSubsystem::openFamilyFace( string_view family, FontWeight weight, FontSlant slant, uint8& outFauxBold, uint8& outFauxItalic )
    {
        outFauxBold                = SW_FALSE;
        outFauxItalic              = SW_FALSE;
        const string familyFaceKey = FontSubsystemInternal::makeFamilyFaceKey( family, weight, slant );
        const auto   iter          = _mapOpenedFamilyFace.find( familyFaceKey );
        if ( iter != _mapOpenedFamilyFace.end() )
        {
            outFauxBold   = iter->second._bFauxBold;
            outFauxItalic = iter->second._bFauxItalic;
            return iter->second._face;
        }

        const ScopedMemoryTag      memoryScope{ kSubsystemMemoryTag };
        OpenedFamilyFace           opened{};
        const FontFamilyDef*       pFamily       = _catalog.findFamily( family );
        const SystemFontFamilyDef* pSystemFamily = pFamily == nullptr ? _catalog.findSystemFamily( family ) : nullptr;
        if ( pFamily != nullptr )
        {
            // 같은 기울기를 먼저 보고, 그 안에서 굵기가 가장 가까운 면(같으면 무거운 쪽)을 고른다. CSS 폰트 매칭의 단순 버전이다.
            const FontFaceDef* pBest           = nullptr;
            bool               bBestSlantMatch = false;
            uint32             bestDistance    = constant::InvalidIndex::kUint32;
            for ( const FontFaceDef& face : pFamily->_listFace )
            {
                const bool   bSlantMatch = face._slant == slant;
                const uint32 distance    = FontSubsystemInternal::computeWeightDistance( weight, face._weight );
                const bool   bHeavierTie = pBest != nullptr && distance == bestDistance && static_cast<uint16>( face._weight ) > static_cast<uint16>( pBest->_weight );
                const bool   bBetter     = pBest == nullptr || ( bSlantMatch && bBestSlantMatch == false ) ||
                                           ( bSlantMatch == bBestSlantMatch && ( distance < bestDistance || bHeavierTie ) );
                if ( bBetter )
                {
                    pBest           = &face;
                    bBestSlantMatch = bSlantMatch;
                    bestDistance    = distance;
                }
            }
            if ( pBest != nullptr )
            {
                const bool bLater = pFamily->_loadPolicy == FontLoadPolicy::OnDemand && tryPrepareFontFile( pBest->_path.getAssetID(), pBest->_faceIndex, true ) == false;
                if ( bLater )
                    return kInvalidFontFaceID;
                opened._face        = openFontFile( pBest->_path.getAssetID(), pBest->_faceIndex, true );
                opened._bFauxBold   = FontSubsystemInternal::needsFauxBold( weight, pBest->_weight ) ? SW_TRUE : SW_FALSE;
                opened._bFauxItalic = slant == FontSlant::Italic && pBest->_slant != FontSlant::Italic ? SW_TRUE : SW_FALSE;
            }
        }
        else if ( pSystemFamily != nullptr )
        {
            const SystemFontFaceDef* pPlatformFace = pSystemFamily->findPlatformFace( build::kPlatformName );
            const string             regularName   = pPlatformFace != nullptr ? pPlatformFace->_regular : string{};
            const string             boldName      = pPlatformFace != nullptr ? pPlatformFace->_bold : string{};
            const uint32             faceIndex     = pPlatformFace != nullptr ? pPlatformFace->_faceIndex : 0u;
            const bool               bWantsBold    = static_cast<uint16>( weight ) >= static_cast<uint16>( FontWeight::SemiBold );
            const bool               bUseBold      = bWantsBold && boldName.empty() == false;
            const string&            fileName      = bUseBold ? boldName : regularName;
            const AbsolutePath       filePath      = _systemFontLocator.findSystemFontFile( fileName );
            if ( filePath.empty() == false )
            {
                const AssetID fileID{ filePath.str() };
                if ( _bOpeningStartupFonts == SW_FALSE && tryPrepareFontFile( fileID, faceIndex, false ) == false )
                    return kInvalidFontFaceID; // 도착할 때까지 사슬의 다음 면이 그린다
                opened._face        = openFontFile( fileID, faceIndex, false );
                opened._bFauxBold   = bWantsBold && bUseBold == false ? SW_TRUE : SW_FALSE;
                opened._bFauxItalic = slant == FontSlant::Italic ? SW_TRUE : SW_FALSE;
            }
        }

        if ( opened._face == kInvalidFontFaceID )
        {
            opened = OpenedFamilyFace{};
            // 카탈로그의 시스템 패밀리는 설치가 기계마다 다르다. 없으면 대체 연쇄의 다음 패밀리를 쓰는 것이 정상이라 Info 로 남긴다.
            // 카탈로그에 없거나 저장소 폰트를 열지 못한 것은 데이터 잘못이라 Warning 으로 남긴다.
            if ( tryClaimWarning( FontSubsystemInternal::makeFamilyWarningKey( family ) ) )
            {
                if ( pSystemFamily != nullptr )
                {
                    SW_LOG_INFO_ID( "FontSubsystem.SystemFontFamilyNot", "[Text] System font family '%#' is not installed on this machine - the next family in the fallback chain is used", string( family ).c_str() );
                }
                else
                {
                    SW_LOG_WARNING_ID( "Text.FontFamilyMissing", "[Text] Font family '%#' is not in the font catalog or could not be opened - the next family in the fallback chain is used",
                                       string( family ).c_str() );
                }
            }
        }
        _mapOpenedFamilyFace.emplace( familyFaceKey, opened );
        outFauxBold   = opened._bFauxBold;
        outFauxItalic = opened._bFauxItalic;
        return opened._face;
    }

    FontFaceID FontSubsystem::openFontFile( const AssetID& assetID, uint32 faceIndex, bool bAssetPath )
    {
        const string& path      = assetID.str();
        const string  lowerPath = StringUtil::toLower( path.c_str() );
        const string  fileKey   = FontSubsystemInternal::makeFileKey( lowerPath, faceIndex );
        const auto    iter      = _mapOpenedFile.find( fileKey );
        if ( iter != _mapOpenedFile.end() )
            return iter->second;

        const ScopedMemoryTag             memoryScope{ kSubsystemMemoryTag };
        FontFaceBytes                     source;
        const auto                        memoryIter  = _mapMemoryFile.find( lowerPath );
        const auto                        pendingIter = _mapPendingFile.find( fileKey );
        const shared_ptr<PendingFontFile> pPending    = pendingIter != _mapPendingFile.end() ? pendingIter->second : nullptr;
        bool                              bRead       = false;
        if ( memoryIter != _mapMemoryFile.end() )
        {
            source._bytes = memoryIter->second;
            bRead         = true;
        }
        else if ( pPending != nullptr && pPending->_read.getState() != AsyncLoadState::Pending )
        {
            bRead  = pPending->_read.getState() == AsyncLoadState::Ready;
            source = std::move( pPending->_read.getValue() );
        }
        else
        {
            bRead = FontSubsystemInternal::readFontFile( assetID, bAssetPath, source );
        }
        source._faceIndex = faceIndex;
        FontFaceID face   = kInvalidFontFaceID;
        if ( bRead )
            face = _rasterizer->loadFace( std::move( source ), path );
        else
            SW_LOG_ERROR_ID( "FontSubsystem.FontFileCouldNot", "[Text] Font file could not be read: %#", path.c_str() );
        _mapOpenedFile.emplace( fileKey, face );
        return face;
    }

    bool FontSubsystem::tryPrepareFontFile( const AssetID& assetID, uint32 faceIndex, bool bAssetPath )
    {
        const string lowerPath = StringUtil::toLower( assetID.str().c_str() );
        const string fileKey   = FontSubsystemInternal::makeFileKey( lowerPath, faceIndex );
        const auto   iter      = _mapPendingFile.find( fileKey );
        if ( iter != _mapPendingFile.end() )
            return iter->second->_read.getState() != AsyncLoadState::Pending;
        const bool bAtHand = ContainerUtil::contains( _mapOpenedFile, fileKey ) || ContainerUtil::contains( _mapMemoryFile, lowerPath );
        if ( bAtHand || AssetLoadOperation::canLoadOnWorker() == false )
            return true;

        const ScopedMemoryTag             memoryScope{ kSubsystemMemoryTag }; // 띄우는 읽기도 이 태그를 잇는다
        const shared_ptr<PendingFontFile> pPending = make_shared<PendingFontFile>();
        pPending->_assetID                         = assetID;
        pPending->_faceIndex                       = faceIndex;
        pPending->_bAssetPath                      = bAssetPath ? SW_TRUE : SW_FALSE;
        _mapPendingFile.emplace( fileKey, pPending );
        engine::EngineScopeUtil::getSubsystem<AssetManager>().getLoadJobGroup().launchLoadJob( "FontFileRead", SW_DELEGATE_LAMBDA( TaskDelegate, [pPending]()
        {
            FontFaceBytes& source = pPending->_read.getValueToFill();
            const bool     bRead  = FontSubsystemInternal::readFontFile( pPending->_assetID, pPending->_bAssetPath == SW_TRUE, source );
            source._mappedFile.preload(); // 비추기만 하면 면 열기 · 윤곽 읽기가 게임 스레드에서 디스크를 기다린다
            pPending->_read.publish( bRead ? AsyncLoadState::Ready : AsyncLoadState::Failed );
        } ) );
        return pPending->_read.getState() != AsyncLoadState::Pending; // 결정적 실행은 낸 자리에서 끝났다
    }

    void FontSubsystem::finishPendingReads()
    {
        vector<string> listDoneKey;
        for ( const auto& [key, pPending] : _mapPendingFile )
        {
            if ( pPending->_read.getState() != AsyncLoadState::Pending )
                listDoneKey.push_back( key );
        }
        if ( listDoneKey.empty() )
            return;
        for ( const string& key : listDoneKey )
        {
            const shared_ptr<PendingFontFile> pPending = _mapPendingFile.find( key )->second;
            (void)openFontFile( pPending->_assetID, pPending->_faceIndex, pPending->_bAssetPath == SW_TRUE ); // 못 읽은 까닭은 여는 쪽이 남긴다
            _mapPendingFile.erase( key );
        }
        invalidateFallbackChains();
        ++_fontRevision;
    }

    bool FontSubsystem::tryClaimWarning( const string& key ) const
    {
        return _warnedOnce.tryClaim( Hash::compute( key, TextCase::Exact ) ); // 이름 표에 넣지 않는다(경고 키는 이름이 아니다)
    }

    SW_ENGINE_SUBSYSTEM( FontSubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
