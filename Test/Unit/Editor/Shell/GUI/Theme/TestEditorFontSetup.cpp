// EditorFontSetupTest — 에디터 글꼴 구성이 글꼴마다 첫 글자의 힌팅 분석을 기동 단계에서 끝내는지(그리는 프레임에 남기지 않는지).
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Editor/Base/Config/EditorAppearanceConfig.h"
#include "Editor/Base/Config/EditorDefaultAssets.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Shell/GUI/Theme/EditorFontSetup.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Text/FontSubsystem.h"

#include "Framework/TestCaseRegistration.h"

#include <imgui.h>
#include <imgui_freetype.h>
#include <imgui_internal.h>

SW_TEST_FILE_BEGIN( TestEditorFontSetup )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorFontSetupTestInternal @brief 실행 중인 에디터의 ImGui 와 떨어진 컨텍스트와, 읽은 글꼴 소스를 적는 FreeType 로더입니다. */
    struct EditorFontSetupTestInternal
    {
        static inline vector<const ImFontConfig*> s_listLoadedSource; ///< 글자를 하나라도 읽은 소스. 로더는 함수 포인터라 받을 자리가 정적이다

        ImGuiContext* _pPrevious;
        ImGuiContext* _pContext;
        ImFontLoader  _loader; ///< 아틀라스가 가리킨다 — 컨텍스트를 지운 뒤 사라진다

        EditorFontSetupTestInternal()
            : _pPrevious{ ImGui::GetCurrentContext() }
            , _pContext{ ImGui::CreateContext() }
            , _loader{ *ImGuiFreeType::GetFontLoader() }
        {
            ImGui::SetCurrentContext( _pContext );
            _loader.FontBakedLoadGlyph = &loadGlyph;
            s_listLoadedSource.clear();
        }

        ~EditorFontSetupTestInternal()
        {
            ImGui::SetCurrentContext( _pPrevious );
            ImGui::DestroyContext( _pContext );
            s_listLoadedSource.clear();
        }

        EditorFontSetupTestInternal( const EditorFontSetupTestInternal& )            = delete;
        EditorFontSetupTestInternal& operator=( const EditorFontSetupTestInternal& ) = delete;

        static bool loadGlyph( ImFontAtlas* pAtlas, ImFontConfig* pSource, ImFontBaked* pBaked, void* pLoaderData, ImWchar codepoint, ImFontGlyph* pOutGlyph, float* pOutAdvanceX )
        {
            const bool bLoaded = ImGuiFreeType::GetFontLoader()->FontBakedLoadGlyph( pAtlas, pSource, pBaked, pLoaderData, codepoint, pOutGlyph, pOutAdvanceX );
            if ( bLoaded )
                s_listLoadedSource.push_back( pSource );
            return bLoaded;
        }
    };
} // namespace

/**
 * @brief [EditorFontSetupTest] 구성이 끝나면 본문 · 고정폭에 병합한 글꼴 소스 모두에서 글자를 하나 이상 읽었다 — 첫 글자의 힌팅 분석이 그리는 프레임에 남지 않는다
 * @details 결함: 소스 여덟이 저마다 처음 그리는 프레임에 분석을 치러, 문서 패널을 처음 연 프레임의 글자 굽기가 1.1 ms 였다.
 */
SW_TEST_CASE( EditorFontSetupTest, EveryFontSourceIsAnalyzedBeforeTheFirstFrame )
{
    EditorDefaultAssets assets;
    SW_REQUIRE_TRUE( EditorDefaultAssets::load( assets ) );
    EditorIconGlyphTable iconTable; // 아틀라스가 글자 범위를 가리킨다 — 컨텍스트보다 먼저 만든다
    SW_REQUIRE_TRUE( iconTable.loadFromAsset( AssetID{ assets._iconGlyphTable.get() } ) );

    EditorFontSetupTestInternal imgui;
    EditorFontSetup             fontSetup;
    SW_REQUIRE_TRUE( fontSetup.apply( iconTable, EditorSubsystem::getSubsystem<FontSubsystem>(), EditorAppearanceConfig{}._themeName, imgui._loader ) );

    const ImFontAtlas& atlas = *ImGui::GetIO().Fonts;
    SW_EXPECT_EQUAL( 8, atlas.Sources.Size ); // (본문 · 고정폭) x (영문 · 한글 · 일본어 · 아이콘)
    for ( const ImFontConfig& source : atlas.Sources )
    {
        SW_EXPECT_TRUE_MSG( VectorUtil::contains( EditorFontSetupTestInternal::s_listLoadedSource, &source ), source.Name );
    }
}

SW_TEST_FILE_END()
