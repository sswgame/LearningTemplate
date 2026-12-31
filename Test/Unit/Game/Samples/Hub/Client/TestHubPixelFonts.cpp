// HubPixelFontsTest — 허브의 픽셀 글꼴 층(game/layers/hub/pixel_fonts): 엔진 글꼴 · 테마 목록에 얹히고, 글꼴 파일이 실제로 열려 한글을 그리며, 미니게임이 고른 테마가 목록에 있다(nogpu).
#define SW_TEST_INTERNAL // 덮어쓰기 층을 엔진 서비스(`AssetComposition`)에 직접 건다
#include "pch.h"

#include "Core/Container/unordered_set.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/Text/FontSubsystem.h"
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"
#include "Engine/UI/Style/UIStyleSheetAsset.h"
#include "Engine/UI/Style/UIThemeSubsystem.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Compose/ScopedAssetTags.h"
#include "Unit/Engine/Text/FontSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestHubPixelFonts )

using namespace sw;

namespace
{
    constexpr const utf8* kPixelFontLayer = "game/layers/hub/pixel_fonts";
} // namespace

/**
 * @brief [HubPixelFontsTest] 층을 얹은 글꼴 목록에서 픽셀 가족 둘이 열리고, 한글이 대체 글꼴이 아니라 그 가족의 면에서 나온다. 엔진 가족은 그대로 남는다
 * @details 가족 이름만 보면 글꼴 파일을 못 열어 기본 글꼴로 넘어간 것을 놓친다.
 */
SW_TEST_CASE( HubPixelFontsTest, PixelFamiliesDrawHangul )
{
    const test::ScopedAssetTags restored{ AssetTagSet{} }; // 층을 되돌린다
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().setLayers( { kPixelFontLayer } ) );
    FontSubsystem fontService;
    SW_REQUIRE_TRUE( FontSubsystemTestAccess::initialize( fontService, AssetID{ engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._fontCatalog.get() } ) );
    SW_EXPECT_NOT_NULL( FontSubsystemTestAccess::getCatalog( fontService ).findFamily( "Pretendard" ) );

    const FontFallbackChain defaultChain = fontService.getOrCreateFallbackChain( FontDesc{} );
    for ( const utf8* const pFamily : { "Galmuri11", "NeoDunggeunmo" } )
    {
        SW_EXPECT_NOT_NULL( FontSubsystemTestAccess::getCatalog( fontService ).findFamily( pFamily ) );
        FontDesc desc{};
        desc._family = pFamily;
        (void)fontService.getOrCreateFallbackChain( desc ); // 처음 고르면 워커가 파일을 읽는다
        FontSubsystemTestAccess::waitPendingReads( fontService );
        const FontFallbackChain chain = fontService.getOrCreateFallbackChain( desc );
        SW_REQUIRE_TRUE( chain._faceCount >= 2 );
        SW_EXPECT_NOT_EQUAL( defaultChain._arrFace[0], chain._arrFace[0] );
        for ( const uint32 codepoint : { 0xAC00u, 0xD7A3u, static_cast<uint32>( 'A' ) } )
        {
            unordered_set<uint32> uniqueReported;
            uint32                glyphIndex = 0;
            SW_EXPECT_EQUAL( chain._arrFace[0], fontService.findFaceForCodepoint( chain, codepoint, glyphIndex, uniqueReported ) );
        }
    }
}

/**
 * @brief [HubPixelFontsTest] 픽셀 글꼴 파일은 기동이 아니라 처음 고를 때 읽는다 — 고르기 전에는 두 파일(6 MB)이 상주하지 않고, 읽는 동안에도 사슬에는 그릴 면이 있다
 * @details 변이: 층의 `_loadPolicy` 를 지우면 기동이 파일을 열어 연 파일 수가 늘지 않는다.
 */
SW_TEST_CASE( HubPixelFontsTest, PixelFontFileIsReadOnFirstUse )
{
    const test::ScopedAssetTags restored{ AssetTagSet{} };
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().setLayers( { kPixelFontLayer } ) );
    FontSubsystem fontService;
    SW_REQUIRE_TRUE( fontService.initializeSubsystem() == SubsystemInitResult::Succeeded );
    (void)fontService.getOrCreateFallbackChain( FontDesc{} );
    const size_t startupFileCount = FontSubsystemTestAccess::getOpenedFileCount( fontService );

    FontDesc desc{};
    desc._family = "Galmuri11";
    SW_EXPECT_TRUE( fontService.getOrCreateFallbackChain( desc )._faceCount >= 1 );
    FontSubsystemTestAccess::waitPendingReads( fontService );
    SW_EXPECT_TRUE( fontService.getOrCreateFallbackChain( desc )._faceCount >= 2 );
    SW_EXPECT_EQUAL( startupFileCount + 1, FontSubsystemTestAccess::getOpenedFileCount( fontService ) );
}

/**
 * @brief [HubPixelFontsTest] 허브 미니게임이 적은 uiTheme 은 모두 층을 얹은 테마 목록에 있고, 픽셀 미니게임 둘은 서로 다른 테마를 고른다. 엔진 테마는 그대로 남는다
 * @details 미니게임 테마가 기본 시트 뒤에 얹은 시트는 글 크기를 정하지 않는다 — 정하면 자막 크기 설정이 듣지 않는다.
 */
SW_TEST_CASE( HubPixelFontsTest, MinigameThemesAreInTheCatalog )
{
    const test::ScopedAssetTags restored{ AssetTagSet{} };
    SW_REQUIRE_TRUE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().setLayers( { kPixelFontLayer } ) );
    UIThemeCatalog themes;
    SW_REQUIRE_TRUE( themes.loadFromAsset( AssetID{ "engine/settings/ui_themes.xml" } ) );
    SW_EXPECT_TRUE( themes._defaultTheme == hashed_string( "default" ) );
    SW_EXPECT_NOT_NULL( themes.findTheme( hashed_string( "highcontrast" ) ) );

    const shared_ptr<const MinigameCatalog> pCatalog = SharedAssetCache<MinigameCatalog>::load( "game/definitions/hub/hub.minigames.xml" ).snapshot();
    SW_REQUIRE_TRUE( pCatalog != nullptr );
    const UIThemeDef* const pDefaultTheme = themes.findTheme( themes._defaultTheme );
    SW_REQUIRE_NOT_NULL( pDefaultTheme );
    UIDocumentCacheSubsystem styleSheets;
    for ( const MinigameDef& definition : pCatalog->getMinigames() )
    {
        if ( definition._uiTheme.empty() )
            continue;
        const UIThemeDef* const pTheme = themes.findTheme( definition._uiTheme );
        SW_EXPECT_TRUE_MSG( pTheme != nullptr, definition._name.c_str() );
        if ( pTheme == nullptr )
            continue;
        for ( size_t index = pDefaultTheme->_listStyleSheet.size(); index < pTheme->_listStyleSheet.size(); ++index )
        {
            const expected<shared_ptr<const UIStyleSheetAsset>> sheet = styleSheets.loadStyleSheet( pTheme->_listStyleSheet[index] );
            SW_REQUIRE_TRUE( sheet.has_value() );
            for ( const UIStyleRule& rule : ( *sheet )->_listRule )
            {
                for ( const UIStyleAssignment& assignment : rule._listAssignment )
                {
                    SW_EXPECT_TRUE_MSG( assignment._field != UIStyleFieldTable::of<&WidgetStyle::_fontSize>(), definition._name.c_str() );
                }
            }
        }
    }
    const MinigameDef* const pTown      = pCatalog->findMinigame( hashed_string( "pixeltown" ) );
    const MinigameDef* const pPixelRoom = pCatalog->findMinigame( hashed_string( "pixelgallery" ) );
    SW_REQUIRE_NOT_NULL( pTown );
    SW_REQUIRE_NOT_NULL( pPixelRoom );
    SW_EXPECT_TRUE( pTown->_uiTheme == hashed_string( "galmuri" ) );
    SW_EXPECT_TRUE( pPixelRoom->_uiTheme == hashed_string( "neodgm" ) );
}

SW_TEST_FILE_END()
