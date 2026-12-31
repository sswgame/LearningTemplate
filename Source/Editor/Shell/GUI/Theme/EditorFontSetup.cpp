#include "pch.h"

#include "Editor/Shell/GUI/Theme/EditorFontSetup.h"

#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Config/EditorThemeColorKey.h"
#include "Editor/Base/Config/EditorThemeConfig.h"
#include "Editor/Base/Config/EditorThemeTokens.h"
#include "Editor/Shell/Widget/EditorWidgets.h"

#include "Engine/Text/FontSubsystem.h"
#include "Engine/Text/SystemFontLocator.h"

#include <imgui.h>
#include <imgui_freetype.h>
#include <imgui_internal.h>

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 글꼴 아틀라스의 시작 한 변(픽셀)입니다. ImGui 기본(512×128)은 두 글꼴의 글자와 아이콘으로 곧 차고, 찰 때마다 그 프레임이 새 텍스처를 만들어
         *        담긴 글자를 모두 옮긴 뒤 전체를 다시 올린다 — 새 글자를 처음 그리는 패널의 첫 프레임이 그 값을 치렀다. 4 MB 로 영문 · 한글 화면이 다시 자라지 않는다.
         */
        constexpr int32 kAtlasMinSide = 1024;

        /**
         * @brief 글꼴 크기와 아이콘 비율을 테마 @p themeName 의 토큰(`Typography.*`)에서 읽습니다. 테마 서브시스템보다 먼저 불리므로 파일을 직접 읽는다.
         * @details 아이콘은 24 격자의 가운데 20 칸에 그려져 있어 em 의 5/6 을 차지합니다. 비율 0.8 이면 아이콘 높이가 본문 크기의 2/3 쯤입니다.
         * @return 토큰을 읽었으면 true. 못 읽으면 이유를 오류로 남기고 false 다(다른 벌이나 ImGui 기본 크기로 대신하지 않는다).
         */
        [[nodiscard]] bool readTypography( const string& themeName, float32& outFontSize, float32& outIconScale )
        {
            const expected<EditorThemeConfig> loaded = EditorThemeTokens::loadTheme( themeName );
            if ( loaded.has_value() == false )
            {
                SW_LOG_ERROR_ID( "EditorFontSetup.EditorFontSizeNeeds", "Editor font size needs the theme '%#' tokens: %#", themeName.c_str(), loaded.error() );
                return false;
            }
            const EditorThemeConfig& theme = *loaded;
            // 테마 서브시스템보다 먼저라 `SW_THEME_METRIC` 이 아니라 읽은 벌에서 찾는다. 두 키는 해석이 양수로 확인했다(`EditorThemeTokens::resolve`).
            outFontSize  = *theme.findMetric( SW_THEME_METRIC_KEY( "Typography", "FontSize" ).getInterned() );
            outIconScale = *theme.findMetric( SW_THEME_METRIC_KEY( "Typography", "IconScale" ).getInterned() );
            return true;
        }
    } // namespace

    bool EditorFontSetup::apply( const EditorIconGlyphTable& iconTable, FontSubsystem& fonts, const string& themeName, const ImFontLoader& fontLoader )
    {
        ImGuiIO& io = ImGui::GetIO();
        io.Fonts->Clear();
        io.Fonts->TexMinWidth  = kAtlasMinSide;
        io.Fonts->TexMinHeight = kAtlasMinSide;

        // FreeType 폰트 로더를 연결한다(앤티에일리어싱 · 힌팅 품질)
        io.Fonts->SetFontLoader( &fontLoader );
        io.Fonts->FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LightHinting;

        float32 fontSize{ 0.0f };
        float32 iconScale{ 0.0f };
        if ( readTypography( themeName, fontSize, iconScale ) == false )
            return false;
        // 후보는 `SystemFontLocator` 의 후보 표다. 하나도 없으면 ImGui 기본 글꼴로 대신하지 않고 멈춘다 — 대신하면 한글 · 아이콘이 빈 상자로 그려져도 원인이 로그 한 줄에 묻힌다.
        const string_view arrIconName[] = { EditorPaths::kIconFontFileName };
        const DiskPath    basePath      = findFontFile( fonts, SystemFontLocator::kArrBaseCandidate );
        const DiskPath    monoPath      = findFontFile( fonts, SystemFontLocator::kArrMonoCandidate );
        const string      koreanPath    = findFontFile( fonts, SystemFontLocator::kArrKoreanCandidate ).str();
        const string      kanaPath      = findFontFile( fonts, SystemFontLocator::kArrJapaneseCandidate ).str();
        const string      iconPath      = findFontFile( fonts, arrIconName ).str();
        if ( basePath.empty() )
            SW_LOG_ERROR_ID( "EditorFontSetup.NoBaseFontEditortooldefaults", "SystemFontLocator::kArrBaseCandidate 의 본문 글꼴이 에디터 팩 fonts/ 와 OS 글꼴 폴더에 없습니다" );
        if ( monoPath.empty() )
            SW_LOG_ERROR_ID( "EditorFontSetup.NoMonospaceFontEditortooldefaults", "SystemFontLocator::kArrMonoCandidate 의 고정폭 글꼴이 에디터 팩 fonts/ 와 OS 글꼴 폴더에 없습니다" );
        if ( koreanPath.empty() )
            SW_LOG_ERROR_ID( "EditorFontSetup.NoKoreanFontEditortooldefaults", "SystemFontLocator::kArrKoreanCandidate 의 한글 글꼴이 에디터 팩 fonts/ 와 OS 글꼴 폴더에 없습니다" );
        if ( kanaPath.empty() )
            SW_LOG_ERROR_ID( "EditorFontSetup.NoJapaneseFontEditortooldefaults", "SystemFontLocator::kArrJapaneseCandidate 의 일본어 글꼴이 에디터 팩 fonts/ 와 OS 글꼴 폴더에 없습니다" );
        if ( iconPath.empty() )
            SW_LOG_ERROR_ID( "EditorFontSetup.EditorIconFontNot", "Editor icon font '%#' not found under editor/fonts", EditorPaths::kIconFontFileName );
        const bool bFontMissing = basePath.empty() || monoPath.empty() || koreanPath.empty() || kanaPath.empty() || iconPath.empty();
        if ( bFontMissing )
            return false;
        if ( readEmRatio( fonts, basePath, _baseEmRatio ) == false || readEmRatio( fonts, monoPath, _monoEmRatio ) == false )
            return false;
        const float32 baseSize = fontSize * _baseEmRatio;
        const float32 monoSize = fontSize * _monoEmRatio;

        ImFont* pBaseFont{ nullptr };
        BLOCK( "Base Font" )
        {
            ImFontConfig baseConfig{};
            baseConfig.OversampleH = 1;
            baseConfig.OversampleV = 1;
            // 명시적 크기가 필요하다. MergeMode 는 명시 크기를 쓴다.
            baseConfig.SizePixels = baseSize;
            pBaseFont             = io.Fonts->AddFontFromFileTTF( basePath.c_str(), baseSize, &baseConfig, io.Fonts->GetGlyphRangesDefault() );
            if ( pBaseFont == nullptr )
            {
                SW_LOG_ERROR_ID( "EditorFontSetup.BaseFontCouldNot", "Base font %# could not be loaded", basePath.c_str() );
                return false;
            }
            SW_LOG_TRACE_ID( "EditorFontSetup.LoadedBaseFont", "Loaded base font: %#", basePath.c_str() );
        }

        // 한글 글꼴에 없는 글자만 일본어 글꼴에서 온다(먼저 병합한 쪽이 이긴다).
        auto mergeCjk = [&]( float32 size, const ImFontConfig& mergeConfig )
        {
            io.Fonts->AddFontFromFileTTF( koreanPath.c_str(), size, &mergeConfig, io.Fonts->GetGlyphRangesKorean() );
            io.Fonts->AddFontFromFileTTF( kanaPath.c_str(), size, &mergeConfig, io.Fonts->GetGlyphRangesJapanese() );
        };

        BLOCK( "Korean Glyph Merge" )
        {
            ImFontConfig mergeConfig{};
            mergeConfig.MergeMode   = true;
            mergeConfig.OversampleH = 2;
            mergeConfig.OversampleV = 1;
            mergeConfig.PixelSnapH  = true;
            mergeCjk( baseSize, mergeConfig );
            SW_LOG_TRACE_ID( "EditorFontSetup.MergedKoreanGlyphs", "Merged Korean glyphs from: %# (Japanese fallback %#)", koreanPath.c_str(), kanaPath.c_str() );
        }

        auto mergeIcons = [&]( float32 size )
        {
            // ImWchar 가 16 비트일 때만 헤더의 범위 배열을 그대로 넘길 수 있다(IMGUI_USE_WCHAR32 를 켜면 이 단언이 알려 준다).
            static_assert( sizeof( ImWchar ) == sizeof( uint16 ), "editor icon glyph range must match ImWchar" ); // 범위 배열은 표가 들고 아틀라스보다 오래 산다
            const float32 iconFontSize = size * iconScale;
            ImFontConfig  iconConfig{};
            iconConfig.MergeMode        = true;
            iconConfig.PixelSnapH       = true;
            iconConfig.GlyphMinAdvanceX = iconFontSize;
            io.Fonts->AddFontFromFileTTF( iconPath.c_str(), iconFontSize, &iconConfig, reinterpret_cast<const ImWchar*>( iconTable.getGlyphRanges().data() ) );
        };
        mergeIcons( baseSize );

        BLOCK( "Monospace font" )
        {
            // 로그 줄에도 한글 · 아이콘이 있다 — 본문과 같은 병합을 고정폭 글꼴에 한 번 더 한다.
            ImFontConfig monoConfig{};
            monoConfig.SizePixels = monoSize;
            ImFont* pMonoFont     = io.Fonts->AddFontFromFileTTF( monoPath.c_str(), monoSize, &monoConfig, io.Fonts->GetGlyphRangesDefault() );
            if ( pMonoFont == nullptr )
            {
                SW_LOG_ERROR_ID( "EditorFontSetup.MonospaceFontCouldNot", "Monospace font %# could not be loaded", monoPath.c_str() );
                return false;
            }
            ImFontConfig mergeConfig{};
            mergeConfig.MergeMode  = true;
            mergeConfig.PixelSnapH = true;
            mergeCjk( monoSize, mergeConfig );
            mergeIcons( monoSize );
            _monoFontIndex = io.Fonts->Fonts.index_from_ptr( io.Fonts->Fonts.find( pMonoFont ) ); // 병합 글꼴은 이 글꼴에 더해진다 — 번호는 그대로다
        }

        analyzeFontSources( *io.Fonts );
        io.FontDefault = pBaseFont;
        return true;
    }

    void EditorFontSetup::analyzeFontSources( ImFontAtlas& atlas )
    {
        // 라틴 · 한글 · 가나 · 한자 — 힌터는 글자 체계마다 한 번 더 분석한다. 아이콘 글꼴처럼 넷 다 없는 글꼴은 제 범위의 첫 글자를 읽는다.
        static constexpr ImWchar kArrScriptSample[] = { 0x0041, 0xAC00, 0x3042, 0x6F22 };
        for ( ImFont* const pFont : atlas.Fonts )
        {
            ImFontBaked* const pBaked      = pFont->GetFontBaked( pFont->LegacySize );
            uint8*             pLoaderData = static_cast<uint8*>( pBaked->FontLoaderDatas ); // 소스 차례로 로더 크기만큼씩 이어져 있다
            for ( ImFontConfig* const pSource : pFont->Sources )
            {
                const ImFontLoader& loader  = pSource->FontLoader != nullptr ? *pSource->FontLoader : *atlas.FontLoader;
                const auto          analyze = [&]( ImWchar codepoint )
                {
                    float32 advance = 0.0f; // 너비만 청하면 글리프를 읽고 힌팅하되 아틀라스에는 굽지 않는다
                    (void)loader.FontBakedLoadGlyph( &atlas, pSource, pBaked, pLoaderData, codepoint, nullptr, &advance );
                };
                for ( const ImWchar codepoint : kArrScriptSample )
                {
                    analyze( codepoint );
                }
                analyze( pSource->GlyphRanges[0] );
                pLoaderData += loader.FontBakedSrcLoaderDataSize;
            }
        }
    }

    EditorFontSetup::EditorFontSetup()
        : _monoFontIndex{ 0 }
        , _baseEmRatio{ 0.0f }
        , _monoEmRatio{ 0.0f }
    {
    }

    float32 EditorFontSetup::toBaseFontSize( float32 emSize ) const
    {
        SW_ASSERT( _baseEmRatio > 0.0f ); // EditorFontSetup::apply 가 먼저 돈다(에디터 기동이 글꼴 → 테마 순)
        return emSize * _baseEmRatio;
    }

    EditorStyleFont EditorFontSetup::getMonoFont() const
    {
        SW_ASSERT( _monoEmRatio > 0.0f ); // EditorFontSetup::apply 가 먼저 돈다
        // 지금 크기(본문 글꼴 단위)를 em 으로 되돌려 고정폭 글꼴 단위로 다시 곱한다 — 두 글꼴의 em 이 같아진다.
        return EditorStyleFont{ ImGui::GetIO().Fonts->Fonts[_monoFontIndex], ImGui::GetStyle().FontSizeBase / _baseEmRatio * _monoEmRatio };
    }

    DiskPath EditorFontSetup::findFontFile( FontSubsystem& fonts, vector_reference<const string_view> listFileName )
    {
        // 에디터 팩의 글꼴 폴더가 먼저다(예전에는 같은 폴더를 두 길 - 도메인 폴더 · 콘텐츠 루트 + 도메인 - 로 두 번 봤다).
        const DiskPath fontsFolder = EditorPaths::findContentFolder( PathUtil::joinPath( constant::path::kEditorPack, EditorPaths::kFontsFolderName ) );
        for ( const string_view name : listFileName )
        {
            if ( name.empty() )
                continue;
            if ( fontsFolder.empty() == false )
            {
                const DiskPath candidate = fontsFolder.join( name );
                if ( FileUtil::isRegularFile( candidate ) )
                    return candidate;
            }
            // 결함: OS 폴더 바로 아래만 봐 리눅스(`truetype/<패밀리>/`)에서 글꼴을 못 찾고 에디터가 서지 못했다 - 엔진의 찾기를 그대로 쓴다.
            const DiskPath systemFont = fonts.findSystemFontFile( name );
            if ( systemFont.empty() == false )
                return systemFont;
        }
        return {};
    }

    bool EditorFontSetup::readEmRatio( FontSubsystem& fonts, const DiskPath& path, float32& outRatio )
    {
        vector<uint8>        bytes;
        const expected<void> read = FileUtil::readFile( path, bytes );
        if ( read.has_value() == false )
        {
            SW_LOG_ERROR_ID( "EditorFontSetup.FontNotRead", "글꼴 %# 을 읽지 못했습니다: %#", path.c_str(), read.error() );
            return false;
        }
        IFontRasterizer& rasterizer = fonts.getRasterizer();
        const FontFaceID face       = rasterizer.loadFace( FontFaceBytes{ std::move( bytes ) }, path.str() );
        FontFaceMetrics  metrics{};
        const bool       bRead = face != kInvalidFontFaceID && rasterizer.tryGetFaceMetrics( face, metrics );
        if ( face != kInvalidFontFaceID )
            rasterizer.unloadFace( face );
        outRatio = metrics._ascender - metrics._descender;
        if ( bRead == false || outRatio <= 0.0f )
        {
            SW_LOG_ERROR_ID( "EditorFontSetup.FontNoUsableAscender", "Font %# has no usable ascender/descender metrics", path.c_str() );
            return false;
        }
        return true;
    }
} // namespace sw::editor
