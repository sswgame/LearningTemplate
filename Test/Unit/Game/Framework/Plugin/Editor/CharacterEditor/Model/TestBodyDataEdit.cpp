// BodyDataEditTest — 캐릭터 편집 창 몸 탭의 데이터 파일 편집(채널 매핑 · 지글 · 체액 경로 · 구간 별칭)이 원소 열쇠 경로로 고치고 되돌리기 한 단계씩이며 주석을 지킨다,
// 몸 표면 집기가 지금 포즈 · 부품 표면까지 보고 맞은 구간 · UV 를 고른다, 배치 층이 집은 UV 로 옮겨진다(nogpu).
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditInteraction.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/AppearanceEditModel.h"
#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/BodyCustomizationViewModel.h"
#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/BodyDataEditModel.h"
#include "Engine/World/Character/Fit/BodySurfacePick.h"
#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/CharacterEditorViewModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Editor/Base/Asset/AssetWriter.h"
#include "Unit/Game/Framework/Plugin/Editor/CharacterEditor/Model/AppearanceEditModelTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"


SW_TEST_FILE_BEGIN( TestBodyDataEdit )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct BodyDataEditModelTestAccess @brief `BodyDataEditModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BodyDataEditModelTestAccess
    {
        static constexpr const utf8* kOpenText = "openText";
        static constexpr const utf8* kSyncText = "syncText";

        static bool          openText( BodyDataEditModel& self, string_view text, const DiskPath& diskPath ) { return test::ReflectedMethod<bool( string_view, const DiskPath& )>::call( self, kOpenText, text, diskPath ); }
        static const string& syncText( BodyDataEditModel& self ) { return test::ReflectedMethod<const string&()>::call( self, kSyncText ); }
    };

    /** @struct BodySurfacePickTestAccess @brief `BodySurfacePick` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BodySurfacePickTestAccess
    {
        static constexpr const utf8* kBuild = "build";

        static void build( vector_reference<const MeshVertex> listVertex, vector_reference<const MeshMorphTarget> listMorphTarget, vector_reference<const float32> listMorphWeight, vector_reference<const MeshSkinVertex> listSkin, const vector<float4x4>& listPalette, const float4x4& world, BodySurfacePick& outSurface, vector_reference<const uint8> listVertexMask = {} ) { test::ReflectedMethod<void( vector_reference<const MeshVertex>, vector_reference<const MeshMorphTarget>, vector_reference<const float32>, vector_reference<const MeshSkinVertex>, const vector<float4x4>&, const float4x4&, BodySurfacePick&, vector_reference<const uint8> )>::callStatic<BodySurfacePick>( kBuild, listVertex, listMorphTarget, listMorphWeight, listSkin, listPalette, world, outSurface, listVertexMask ); }
    };

    /** @struct BodySurfaceHitTestAccess @brief `BodySurfaceHit` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BodySurfaceHitTestAccess
    {
        static constexpr const utf8* kFindSection = "findSection";

        static optional<uint32> findSection( vector_reference<const MeshSection> listSection, uint32 triangle ) { return test::ReflectedMethod<optional<uint32>( vector_reference<const MeshSection>, uint32 )>::callStatic<BodySurfaceHit>( kFindSection, listSection, triangle ); }
    };

    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    /** @brief 속성 글을 수로 읽습니다(쓰는 쪽의 자릿수 형식에 기대지 않는다). */
    float32 readNumber( const string& text )
    {
        float32 value = -1.0f;
        (void)StringUtil::parseFloat( text, value ); // 수가 아니면 -1 이라 부르는 쪽의 비교가 진다
        return value;
    }

    constexpr const utf8* kProfilesText = R"(<?xml version="1.0" encoding="utf-8"?>
<!-- 설명 주석 — 저장해도 남아야 한다 -->
<BodyProfileCatalog>
  <BodyProfile id="Base"><Jiggle group="Torso" stiffness="0.35"/><Fluid name="TearL" channel="Tear" trigger="Cry" path="0.4 0.4; 0.4 0.5"/></BodyProfile>
  <BodyProfile id="Hero" _base="Base"/>
</BodyProfileCatalog>)";
} // namespace

/**
 * @brief [BodyDataEditTest] 파생 프로필의 지글을 처음 고치면 그 프로필에 덮어쓰기 원소가 생기고, 끌기는 한 단계로 합쳐지며, 되돌리면 원래 글이다
 */
SW_TEST_CASE( BodyDataEditTest, JiggleOverrideCoalescesAndUndoes )
{
    CommandStack      profilesStack{ kTestLimit };
    EditInteraction   interaction{ EditInteraction::Continuous }; // 창의 읽기 함수 자리 — 슬라이더를 끄는 중이다
    BodyDataEditModel profiles{ profilesStack, SW_DELEGATE_LAMBDA( BodyDataEditModel::InteractionDelegate, [&interaction]()
    { return interaction; } ) };
    SW_REQUIRE_TRUE( BodyDataEditModelTestAccess::openText( profiles, kProfilesText, {} ) );
    const string opened = BodyDataEditModelTestAccess::syncText( profiles );
    SW_EXPECT_FALSE( profiles.isUnsaved() );
    SW_EXPECT_TRUE( opened.find( "설명 주석" ) != string::npos ); // 주석을 남긴 채 읽는다

    SW_REQUIRE_TRUE( BodyCustomizationViewModel::setJiggleValue( profiles, hashed_string( "Hero" ), hashed_string( "Torso" ), "stiffness", 0.5f ) );
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::setJiggleValue( profiles, hashed_string( "Hero" ), hashed_string( "Torso" ), "stiffness", 0.6f ) );
    const BodyDataEditModel::ElementKey arrHero[] = {
        BodyDataEditModel::ElementKey{"BodyProfile",    "id",  "Hero"},
        BodyDataEditModel::ElementKey{     "Jiggle", "group", "Torso"}
    };
    const BodyDataEditModel::ElementKey arrBase[] = {
        BodyDataEditModel::ElementKey{"BodyProfile",    "id",  "Base"},
        BodyDataEditModel::ElementKey{     "Jiggle", "group", "Torso"}
    };
    SW_EXPECT_NEAR( 0.6f, readNumber( profiles.readAttribute( arrHero, "stiffness" ) ), 1e-5f );
    SW_EXPECT_EQUAL( string( "0.35" ), profiles.readAttribute( arrBase, "stiffness" ) ); // 부모는 그대로다
    SW_EXPECT_TRUE( profiles.isUnsaved() );
    SW_EXPECT_TRUE( BodyDataEditModelTestAccess::syncText( profiles ).find( "설명 주석" ) != string::npos );
    // 같은 값은 기록하지 않는다.
    SW_EXPECT_FALSE( BodyCustomizationViewModel::setJiggleValue( profiles, hashed_string( "Hero" ), hashed_string( "Torso" ), "stiffness", 0.6f ) );

    SW_EXPECT_EQUAL( size_t{ 0 }, profilesStack.getCommandCount() ); // 끄는 동안은 쥐고 올리지 않는다
    interaction = EditInteraction::Commit;                           // 놓았다
    profiles.flushEdit();
    SW_EXPECT_EQUAL( size_t{ 1 }, profilesStack.getCommandCount() );
    SW_REQUIRE_TRUE( profilesStack.undo() ); // 끈 두 값이 한 단계다
    SW_EXPECT_FALSE( profiles.hasElement( arrHero ) );
    SW_EXPECT_EQUAL( opened, BodyDataEditModelTestAccess::syncText( profiles ) );
    SW_EXPECT_FALSE( profiles.isUnsaved() );
    SW_REQUIRE_TRUE( profilesStack.redo() );
    SW_EXPECT_NEAR( 0.6f, readNumber( profiles.readAttribute( arrHero, "stiffness" ) ), 1e-5f );
}

/** @brief [BodyDataEditTest] "Don't Save" 는 몸 데이터의 편집을 버리고 연 글로 돌아간다(미저장이 남지 않는다) */
SW_TEST_CASE( BodyDataEditTest, RevertToSavedDiscardsEdits )
{
    CommandStack      profilesStack{ kTestLimit };
    BodyDataEditModel profiles{ profilesStack };
    SW_REQUIRE_TRUE( BodyDataEditModelTestAccess::openText( profiles, kProfilesText, {} ) );
    const string opened = BodyDataEditModelTestAccess::syncText( profiles );
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::setJiggleValue( profiles, hashed_string( "Hero" ), hashed_string( "Torso" ), "stiffness", 0.5f ) );
    SW_REQUIRE_TRUE( profiles.isUnsaved() );

    SW_REQUIRE_TRUE( profiles.revertToSaved() );
    SW_EXPECT_FALSE( profiles.isUnsaved() );
    SW_EXPECT_EQUAL( opened, BodyDataEditModelTestAccess::syncText( profiles ) );
}

/**
 * @brief [BodyDataEditTest] 끄는 동안 글을 읽지 않아도(글을 굳히지 않은 편집) 놓은 뒤 되돌리기 · 다시 하기가 편집 전 · 후 글을 돌려준다
 * @details 글은 단계를 올리거나 읽을 때 굳힌다(`BodyDataEditModel::syncText`). 첫 케이스는 끄는 중에 `syncText` 를 불러 굳힌 길만 본다.
 */
SW_TEST_CASE( BodyDataEditTest, HeldEditsWithoutTextReadUndoAndRedo )
{
    CommandStack      profilesStack{ kTestLimit };
    EditInteraction   interaction{ EditInteraction::Continuous };
    BodyDataEditModel profiles{ profilesStack, SW_DELEGATE_LAMBDA( BodyDataEditModel::InteractionDelegate, [&interaction]()
    { return interaction; } ) };
    SW_REQUIRE_TRUE( BodyDataEditModelTestAccess::openText( profiles, kProfilesText, {} ) );
    const string opened = BodyDataEditModelTestAccess::syncText( profiles );
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::setJiggleValue( profiles, hashed_string( "Base" ), hashed_string( "Torso" ), "stiffness", 0.5f ) );
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::setJiggleValue( profiles, hashed_string( "Base" ), hashed_string( "Torso" ), "stiffness", 0.75f ) );
    interaction = EditInteraction::Commit;
    profiles.flushEdit();
    SW_REQUIRE_TRUE( profilesStack.undo() );
    SW_EXPECT_EQUAL( opened, BodyDataEditModelTestAccess::syncText( profiles ) );
    SW_REQUIRE_TRUE( profilesStack.redo() );
    SW_EXPECT_TRUE( BodyDataEditModelTestAccess::syncText( profiles ).find( "0.75" ) != string::npos );
    SW_EXPECT_TRUE( BodyDataEditModelTestAccess::syncText( profiles ).find( "설명 주석" ) != string::npos );

    // 끌기 없는 편집 하나 뒤에 되돌리면 그 편집 전 글(위의 다시 하기 결과)이다.
    const string afterRedo = BodyDataEditModelTestAccess::syncText( profiles );
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::setJiggleValue( profiles, hashed_string( "Base" ), hashed_string( "Torso" ), "stiffness", 0.25f ) );
    SW_REQUIRE_TRUE( profilesStack.undo() );
    SW_EXPECT_EQUAL( afterRedo, BodyDataEditModelTestAccess::syncText( profiles ) );
}

/**
 * @brief [BodyDataEditBench] 큰 몸 프로필 파일에서 슬라이더 끌기 한 번(120 프레임 편집 → 놓기 → 되돌리기)의 시간입니다. 글은 단계를 올릴 때만 굳힌다.
 * @details 값만 로그로 남긴다(문턱은 통합이 정한다). 편집마다 글을 굳히던 판과 같은 명령으로 견준다.
 */
SW_TEST_CASE( BodyDataEditBench, HeldDragCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    static constexpr uint32 kProfileCount = 400;
    static constexpr uint32 kFrameCount   = 120;
    string                  text          = "<BodyProfileCatalog>\n";
    for ( uint32 index = 0; index < kProfileCount; ++index )
    {
        StringBuilder<constant::buffer::kMax256> line;
        line.appendFormat( "  <BodyProfile id=\"P%#\"><Jiggle group=\"Torso\" stiffness=\"0.35\" damping=\"0.2\"/><Jiggle group=\"Hair\" stiffness=\"0.1\"/></BodyProfile>\n", index );
        text += line.toString();
    }
    text += "</BodyProfileCatalog>";

    CommandStack      profilesStack{ kTestLimit };
    EditInteraction   interaction{ EditInteraction::Continuous };
    BodyDataEditModel profiles{ profilesStack, SW_DELEGATE_LAMBDA( BodyDataEditModel::InteractionDelegate, [&interaction]()
    { return interaction; } ) };
    SW_REQUIRE_TRUE( BodyDataEditModelTestAccess::openText( profiles, text, {} ) );
    const Stopwatch watch;
    for ( uint32 frame = 0; frame < kFrameCount; ++frame )
    {
        (void)BodyCustomizationViewModel::setJiggleValue( profiles, hashed_string( "P7" ), hashed_string( "Torso" ), "stiffness", 0.4f + 0.001f * static_cast<float32>( frame ) );
    }
    interaction = EditInteraction::Commit;
    profiles.flushEdit();
    SW_REQUIRE_TRUE( profilesStack.undo() );
    SW_LOG_INFO_ID( "BodyDataEditBench.HeldDragCost", "%# profiles, %# held edits + flush + undo: %# us (last serialize %# us, text %# bytes)", kProfileCount, kFrameCount,
                    watch.getElapsed().toMicroseconds(), profiles.getLastSerializeMicros(), BodyDataEditModelTestAccess::syncText( profiles ).size() );
}

/**
 * @brief [BodyDataEditTest] 체액 경로는 "u v; u v" 로 쓰고 점이 둘 미만이면 거절한다, 채널 축 더하기 · 받지 않음 선언 · 구간 별칭이 그 원소를 짚는다
 */
SW_TEST_CASE( BodyDataEditTest, FluidPathAxisAndAliasEdits )
{
    CommandStack      profilesStack{ kTestLimit };
    BodyDataEditModel profiles{ profilesStack };
    SW_REQUIRE_TRUE( BodyDataEditModelTestAccess::openText( profiles, kProfilesText, {} ) );
    const float2 arrPoint[] = {
        float2{0.25f,  0.5f},
        float2{ 0.5f, 0.75f},
        float2{ 0.5f,  1.0f}
    };
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::setFluidPath( profiles, hashed_string( "Base" ), hashed_string( "TearL" ), arrPoint ) );
    const BodyDataEditModel::ElementKey arrFluid[] = {
        BodyDataEditModel::ElementKey{"BodyProfile",   "id",  "Base"},
        BodyDataEditModel::ElementKey{      "Fluid", "name", "TearL"}
    };
    const string path = profiles.readAttribute( arrFluid, "path" );
    SW_EXPECT_EQUAL( 2, ContainerUtil::countIf( path, []( const utf8 character )
                        { return character == ';'; } ) ); // 점 셋 = 구분 둘
    SW_EXPECT_NEAR( 0.25f, readNumber( path.substr( 0, path.find( ' ' ) ) ), 1e-5f );
    SW_EXPECT_FALSE( BodyCustomizationViewModel::setFluidPath( profiles, hashed_string( "Base" ), hashed_string( "TearL" ), vector_reference<const float2>( arrPoint, 1 ) ) );

    CommandStack      shapesStack{ kTestLimit };
    BodyDataEditModel shapes{ shapesStack };
    SW_REQUIRE_TRUE( BodyDataEditModelTestAccess::openText( shapes, R"(<BodyShapeSet><Axis name="Waist.Width" min="-1" max="1" default="0"/></BodyShapeSet>)", {} ) );
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::addAxis( shapes, hashed_string( "Bust.Lift" ) ) );
    const BodyDataEditModel::ElementKey arrAxis[] = {
        BodyDataEditModel::ElementKey{ "Axis", "name", "Bust.Lift" }
    };
    SW_EXPECT_NEAR( BodyCustomizationViewModel::kNewAxisMin, readNumber( shapes.readAttribute( arrAxis, "min" ) ), 1e-5f );
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::declareUnsupported( shapes, hashed_string( "Tail.Length" ) ) );
    SW_EXPECT_FALSE( BodyCustomizationViewModel::declareUnsupported( shapes, hashed_string( "Tail.Length" ) ) ); // 이미 있다
    SW_REQUIRE_TRUE( shapesStack.undo() );
    SW_REQUIRE_TRUE( shapesStack.undo() );
    SW_EXPECT_FALSE( shapes.hasElement( arrAxis ) );

    CommandStack      visualsStack{ kTestLimit };
    BodyDataEditModel visuals{ visualsStack };
    SW_REQUIRE_TRUE( BodyDataEditModelTestAccess::openText( visuals, R"(<ItemVisualCatalog><ItemVisual id="suit"><Part name="Body" type="Skinned" mesh="suit.mesh"><Section name="mi_cloth" material="cloth.material"/></Part></ItemVisual></ItemVisualCatalog>)", {} ) );
    BodyCustomizationViewState::SectionRow row;
    row._visual  = hashed_string( "suit" );
    row._part    = hashed_string( "Body" );
    row._section = hashed_string( "mi_cloth" );
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::setSectionAlias( visuals, row, "cloth_main" ) );
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::setSectionDyeable( visuals, row, false ) );
    const BodyDataEditModel::ElementKey arrSection[] = {
        BodyDataEditModel::ElementKey{"ItemVisual",   "id",     "suit"},
        BodyDataEditModel::ElementKey{      "Part", "name",     "Body"},
        BodyDataEditModel::ElementKey{   "Section", "name", "mi_cloth"}
    };
    SW_EXPECT_EQUAL( string( "cloth_main" ), visuals.readAttribute( arrSection, "alias" ) );
    SW_EXPECT_EQUAL( string( "false" ), visuals.readAttribute( arrSection, "dyeable" ) );
    SW_EXPECT_EQUAL( string( "cloth.material" ), visuals.readAttribute( arrSection, "material" ) );
}

/**
 * @brief [BodyDataEditTest] 주름 세기 · 마스크 · 표정 무게는 파일이 적는 속성 이름으로 그 원소를 짚는다
 * @details 편집 모델은 속성 이름을 런타임 칸에서 얻는다. 여기는 파일 철자를 글자로 적어 견준다 — 칸 이름을 바꿔 파일 철자가 달라지면 진다.
 */
SW_TEST_CASE( BodyDataEditTest, WrinkleEditsUseTheFileAttributeNames )
{
    CommandStack      profilesStack{ kTestLimit };
    BodyDataEditModel profiles{ profilesStack };
    SW_REQUIRE_TRUE( BodyDataEditModelTestAccess::openText( profiles, kProfilesText, {} ) );
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::setWrinkleIntensity( profiles, hashed_string( "Base" ), 0.5f ) );
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::setWrinkleMask( profiles, hashed_string( "Base" ), hashed_string( "Brow" ), 3 ) );
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::setWrinkleWeight( profiles, hashed_string( "Base" ), hashed_string( "Brow" ), hashed_string( "Smile" ), 0.25f ) );
    const BodyDataEditModel::ElementKey arrSource[] = {
        BodyDataEditModel::ElementKey{"BodyProfile",         "id",  "Base"},
        BodyDataEditModel::ElementKey{    "Wrinkle",     "region",  "Brow"},
        BodyDataEditModel::ElementKey{     "Source", "expression", "Smile"}
    };
    SW_EXPECT_NEAR( 0.5f, readNumber( profiles.readAttribute( vector_reference<const BodyDataEditModel::ElementKey>( arrSource, 1 ), "wrinkleIntensity" ) ), 1e-5f );
    SW_EXPECT_EQUAL( string( "3" ), profiles.readAttribute( vector_reference<const BodyDataEditModel::ElementKey>( arrSource, 2 ), "mask" ) );
    SW_EXPECT_NEAR( 0.25f, readNumber( profiles.readAttribute( arrSource, "weight" ) ), 1e-5f );
}

/**
 * @brief [BodyDataEditTest] 표면 집기는 가장 가까운 삼각형의 구간과 무게중심 UV 를 고르고, 비껴가면 false 다
 * @details 같은 xy 의 두 사각형(z = 0 구간 front, z = 1 구간 back)에 -z 쪽으로 쏜 광선은 z = 1 의 back 을 먼저 맞힌다.
 */
SW_TEST_CASE( BodyDataEditTest, SurfacePickFindsNearestSectionAndUV )
{
    vector<MeshVertex> listVertex( 8 );
    const float32      arrCorner[4][2] = {
        {0.0f, 0.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
        {0.0f, 1.0f}
    };
    for ( uint32 layer = 0; layer < 2; ++layer )
    {
        for ( uint32 corner = 0; corner < 4; ++corner )
        {
            MeshVertex& vertex     = listVertex[layer * 4 + corner];
            vertex._arrPosition[0] = arrCorner[corner][0];
            vertex._arrPosition[1] = arrCorner[corner][1];
            vertex._arrPosition[2] = static_cast<float32>( layer );
            vertex._arrUV[0]       = arrCorner[corner][0];
            vertex._arrUV[1]       = arrCorner[corner][1];
        }
    }
    const vector<uint32>      listIndex{ 0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7 };
    const vector<MeshSection> listSection{
        MeshSection{hashed_string( "front" ), 0, 6, MeshViewVisibility::Both},
        MeshSection{ hashed_string( "back" ), 6, 6, MeshViewVisibility::Both}
    };

    vector<BodySurfacePick> listSurface( 1 );
    BodySurfacePickTestAccess::build( listVertex, {}, {}, {}, {}, float4x4::Identity, listSurface[0] );
    listSurface[0]._listIndex   = listIndex;
    listSurface[0]._listSection = listSection;

    BodySurfaceHit hit{};
    SW_REQUIRE_TRUE( BodySurfaceHit::pick( listSurface, float3{ 0.25f, 0.75f, 5.0f }, float3{ 0.0f, 0.0f, -1.0f }, hit ) );
    SW_EXPECT_EQUAL( 0u, hit._surface );
    SW_EXPECT_TRUE( hit._section == 1u );
    SW_EXPECT_NEAR( 4.0f, hit._distance, 1e-4f );
    SW_EXPECT_NEAR( 0.25f, hit._uv._x, 1e-4f );
    SW_EXPECT_NEAR( 0.75f, hit._uv._y, 1e-4f );
    SW_EXPECT_FALSE( BodySurfaceHit::pick( listSurface, float3{ 3.0f, 3.0f, 5.0f }, float3{ 0.0f, 0.0f, -1.0f }, hit ) );
    SW_EXPECT_TRUE( BodySurfaceHitTestAccess::findSection( listSection, 9 ).has_value() == false );
}

/**
 * @brief [BodyDataEditTest] 표면 집기는 지금 포즈(스킨 팔레트로 CPU 스키닝한 자리)로 맞추고, 여러 표면(몸 · 부품) 중 가장 가까운 것을 고른다
 * @details 본 0 에 묶인 사각형을 팔레트가 x 로 2 옮기면 바인드 자리(x 0.25)는 비껴가고 옮긴 자리(x 2.25)를 맞힌다. 앞에 둔 둘째 표면(부품)이 몸을 가린다.
 */
SW_TEST_CASE( BodyDataEditTest, SurfacePickFollowsPoseAndParts )
{
    vector<MeshVertex> listVertex( 4 );
    const float32      arrCorner[4][2] = {
        {0.0f, 0.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
        {0.0f, 1.0f}
    };
    for ( uint32 corner = 0; corner < 4; ++corner )
    {
        listVertex[corner]._arrPosition[0] = arrCorner[corner][0];
        listVertex[corner]._arrPosition[1] = arrCorner[corner][1];
        listVertex[corner]._arrUV[0]       = arrCorner[corner][0];
        listVertex[corner]._arrUV[1]       = arrCorner[corner][1];
    }
    const vector<uint32>         listIndex{ 0, 1, 2, 0, 2, 3 };
    const vector<MeshSkinVertex> listSkin( 4 ); // 기본 영향 — 본 0 에 가중치 1
    const vector<float4x4>       listPalette{ float4x4::makeTranslation( 2.0f, 0.0f, 0.0f ) };

    vector<BodySurfacePick> listSurface( 1 );
    BodySurfacePickTestAccess::build( listVertex, {}, {}, listSkin, listPalette, float4x4::Identity, listSurface[0] );
    listSurface[0]._listIndex = listIndex;

    BodySurfaceHit hit{};
    SW_EXPECT_FALSE( BodySurfaceHit::pick( listSurface, float3{ 0.25f, 0.5f, 5.0f }, float3{ 0.0f, 0.0f, -1.0f }, hit ) );
    SW_REQUIRE_TRUE( BodySurfaceHit::pick( listSurface, float3{ 2.25f, 0.5f, 5.0f }, float3{ 0.0f, 0.0f, -1.0f }, hit ) );
    SW_EXPECT_NEAR( 2.25f, hit._position._x, 1e-4f );
    SW_EXPECT_NEAR( 0.25f, hit._uv._x, 1e-4f );

    // 정점 마스크 — 윤곽선은 긋는 정점만 옮긴다. 마스크 0 인 정점 자리는 쓰지 않는다.
    const vector<uint8> listVertexMask{ 0, 1, 0, 0 };
    BodySurfacePick     masked{};
    BodySurfacePickTestAccess::build( listVertex, {}, {}, listSkin, listPalette, float4x4::Identity, masked, listVertexMask );
    SW_REQUIRE_TRUE( masked._listPosition.size() == 4u );
    SW_EXPECT_NEAR( 3.0f, masked._listPosition[1]._x, 1e-4f );
    SW_EXPECT_TRUE( MathUtil::abs( masked._listPosition[0]._x - 2.0f ) > 1e-4f ); // 마스크 0 인 정점은 스키닝한 자리(x 2)로 옮기지 않는다

    // 부품 표면 — 같은 사각형을 몸 앞(z = 1)에 단단하게 둔다.
    listSurface.emplace_back();
    BodySurfacePickTestAccess::build( listVertex, {}, {}, {}, {}, float4x4::makeTranslation( 2.0f, 0.0f, 1.0f ), listSurface[1] );
    listSurface[1]._listIndex = listIndex;
    SW_REQUIRE_TRUE( BodySurfaceHit::pick( listSurface, float3{ 2.25f, 0.5f, 5.0f }, float3{ 0.0f, 0.0f, -1.0f }, hit ) );
    SW_EXPECT_EQUAL( 1u, hit._surface );
    SW_EXPECT_NEAR( 4.0f, hit._distance, 1e-4f );
}

/**
 * @brief [BodyDataEditTest] 표면 집기는 모프 타깃 가중치(표정)만큼 옮긴 자리로 맞춘다 — 가중치 수가 타깃 수와 다르면 모프를 넣지 않는다
 * @details 정점 넷을 모두 x 로 4 옮기는 타깃에 가중치 0.5 면 사각형은 x 2 ~ 3 에 있다(그 뒤 팔레트 · 월드는 그대로).
 */
SW_TEST_CASE( BodyDataEditTest, SurfacePickAppliesMorphWeights )
{
    vector<MeshVertex> listVertex( 4 );
    const float32      arrCorner[4][2] = {
        {0.0f, 0.0f},
        {1.0f, 0.0f},
        {1.0f, 1.0f},
        {0.0f, 1.0f}
    };
    MeshMorphTarget target;
    target._name = hashed_string( "smile" );
    for ( uint32 corner = 0; corner < 4; ++corner )
    {
        listVertex[corner]._arrPosition[0] = arrCorner[corner][0];
        listVertex[corner]._arrPosition[1] = arrCorner[corner][1];
        MeshMorphTarget::Delta delta;
        delta._vertexIndex = corner;
        delta._position    = float3{ 4.0f, 0.0f, 0.0f };
        target._listDelta.push_back( delta );
    }
    const vector<MeshMorphTarget> listTarget{ target };
    const vector<float32>         listWeight{ 0.5f };
    const vector<uint32>          listIndex{ 0, 1, 2, 0, 2, 3 };

    vector<BodySurfacePick> listSurface( 1 );
    BodySurfacePickTestAccess::build( listVertex, listTarget, listWeight, {}, {}, float4x4::Identity, listSurface[0] );
    listSurface[0]._listIndex = listIndex;
    BodySurfaceHit hit{};
    SW_EXPECT_FALSE( BodySurfaceHit::pick( listSurface, float3{ 0.5f, 0.5f, 5.0f }, float3{ 0.0f, 0.0f, -1.0f }, hit ) );
    SW_REQUIRE_TRUE( BodySurfaceHit::pick( listSurface, float3{ 2.5f, 0.5f, 5.0f }, float3{ 0.0f, 0.0f, -1.0f }, hit ) );
    SW_EXPECT_NEAR( 2.5f, hit._position._x, 1e-4f );

    BodySurfacePickTestAccess::build( listVertex, listTarget, {}, {}, {}, float4x4::Identity, listSurface[0] ); // 가중치가 없으면 레스트 그대로
    SW_EXPECT_TRUE( BodySurfaceHit::pick( listSurface, float3{ 0.5f, 0.5f, 5.0f }, float3{ 0.0f, 0.0f, -1.0f }, hit ) );
}

/**
 * @brief [BodyDataEditTest] 집기 표면은 입력이 같으면 다시 짓지 않고, 월드 · 팔레트 · 메시 내용이 바뀌면 다시 짓는다
 */
SW_TEST_CASE( BodyDataEditTest, PickSurfaceRebuildsOnlyWhenItsInputChanges )
{
    const shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( mesh->setGeometry( vector<MeshVertex>( 3 ), vector<uint32>{ 0, 1, 2 } ) );
    const vector<float32> listNoWeight{};
    vector<float4x4>      listPalette{};
    float4x4              world = float4x4::Identity;
    vector<uint8>         listVertexMask{};
    BodySurfacePick       surface{};
    // 다시 지었는지는 자리에 적어 둔 표식 값이 지워졌는지로 본다.
    constexpr float32 kMark     = 100.0f;
    const auto        isRebuilt = [&]()
    {
        surface.refresh( *mesh, listNoWeight, listPalette, world, listVertexMask );
        const bool bRebuilt          = surface._listPosition[0]._y != kMark;
        surface._listPosition[0]._y = kMark;
        return bRebuilt;
    };
    SW_EXPECT_TRUE( isRebuilt() );
    SW_EXPECT_FALSE( isRebuilt() );
    world = float4x4::makeTranslation( 1.0f, 0.0f, 0.0f );
    SW_EXPECT_TRUE( isRebuilt() );
    SW_EXPECT_NEAR( 1.0f, surface._listPosition[0]._x, 1e-6f );
    listPalette.push_back( float4x4::Identity );
    SW_EXPECT_TRUE( isRebuilt() );
    SW_REQUIRE_TRUE( mesh->setGeometry( vector<MeshVertex>( 3 ), vector<uint32>{ 0, 1, 2 } ) ); // 새 내용 토큰
    SW_EXPECT_TRUE( isRebuilt() );
    SW_EXPECT_FALSE( isRebuilt() );
    listVertexMask = { 1, 0, 0 }; // 마스크만 바뀌어도 다시 짓는다 — 부분 표면을 전체 표면으로 쓰지 않는다
    SW_EXPECT_TRUE( isRebuilt() );
    SW_EXPECT_FALSE( isRebuilt() );
    listVertexMask.clear();
    SW_EXPECT_TRUE( isRebuilt() );
}

/**
 * @brief [BodyDataEditTest] 배치 층은 집은 UV 로 옮겨지고(범위 밖은 끝에서 자른다) 끄는 동안 한 되돌리기 단계다
 */
SW_TEST_CASE( BodyDataEditTest, PlaceSkinLayerFromPickedUV )
{
    CommandStack        modelStack{ kTestLimit };
    EditInteraction     interaction{ EditInteraction::Commit }; // 창의 읽기 함수 자리 — 몸 표면 층 끌기
    AppearanceEditModel model{ modelStack, SW_DELEGATE_LAMBDA( AppearanceEditModel::InteractionDelegate, [&interaction]()
    { return interaction; } ) };
    AppearanceEditModelTestAccess::setSelection( model, AppearanceSelection{} );
    SW_REQUIRE_TRUE( model.addSkinLayer( hashed_string( "rose" ), SRGBColor{}, 1.0f ) );
    interaction = EditInteraction::Continuous; // 눌렀다
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::placeSkinLayer( model, 0, float2{ 0.3f, 0.4f } ) );
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::placeSkinLayer( model, 0, float2{ 1.5f, 0.6f } ) );
    SW_EXPECT_NEAR( 1.0f, model.getSelection()._listSkinLayer[0]._offset._x, 1e-6f );
    SW_EXPECT_NEAR( 0.6f, model.getSelection()._listSkinLayer[0]._offset._y, 1e-4f );
    SW_EXPECT_FALSE( BodyCustomizationViewModel::placeSkinLayer( model, 3, float2{ 0.5f, 0.5f } ) );
    interaction = EditInteraction::Commit; // 놓았다
    model.flushEdit();
    SW_EXPECT_EQUAL( size_t{ 2 }, modelStack.getCommandCount() ); // 층 더하기 + 끌기 한 번
    SW_REQUIRE_TRUE( modelStack.undo() );                         // 끈 두 배치가 한 단계다
    SW_EXPECT_NEAR( 0.5f, model.getSelection()._listSkinLayer[0]._offset._x, 1e-6f );
}

/** @brief [CharacterEditorViewModelTest] 몸 데이터 편집도 문서의 미저장이다 — 패널의 미저장 표시 · 닫기 확인이 보는 `isUnsaved` 에 빠져 있으면 창을 닫을 때 편집이 사라진다(감사 G-12) */
SW_TEST_CASE( CharacterEditorViewModelTest, BodyDataEditsMakeTheDocumentDirty )
{
    AssetWriter              writer{ AssetWriteBaseline::Captured };
    CommandStack             stack{ kTestLimit };
    CharacterEditorViewModel model{ writer, stack, CharacterEditorViewModel::InteractionDelegate{} };
    SW_EXPECT_FALSE( model.isUnsaved() );
    BodyDataEditModel& shapes = model.getBodyData().getModel( &CharacterBodyDataFileNames::_pShapes );
    SW_REQUIRE_TRUE( BodyDataEditModelTestAccess::openText( shapes, R"(<BodyShapeSet><Axis name="Waist.Width" min="-1" max="1" default="0"/></BodyShapeSet>)", {} ) );
    SW_EXPECT_FALSE( model.isUnsaved() );
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::addAxis( shapes, hashed_string( "Bust.Lift" ) ) );
    SW_EXPECT_TRUE( model.isUnsaved() );
    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_FALSE( model.isUnsaved() );
}

/** @brief [CharacterEditorViewModelTest] 창의 "Don't Save"(`revert`)는 몸 데이터 셋의 편집을 모두 버린다 */
SW_TEST_CASE( CharacterEditorViewModelTest, RevertDiscardsBodyDataEdits )
{
    AssetWriter              writer{ AssetWriteBaseline::Captured };
    CommandStack             stack{ kTestLimit };
    CharacterEditorViewModel model{ writer, stack, CharacterEditorViewModel::InteractionDelegate{} };
    BodyDataEditModel&       shapes   = model.getBodyData().getModel( &CharacterBodyDataFileNames::_pShapes );
    BodyDataEditModel&       profiles = model.getBodyData().getModel( &CharacterBodyDataFileNames::_pProfiles );
    BodyDataEditModel&       visuals  = model.getBodyData().getModel( &CharacterBodyDataFileNames::_pVisuals );
    SW_REQUIRE_TRUE( BodyDataEditModelTestAccess::openText( shapes, R"(<BodyShapeSet><Axis name="Waist.Width" min="-1" max="1" default="0"/></BodyShapeSet>)", {} ) );
    SW_REQUIRE_TRUE( BodyDataEditModelTestAccess::openText( profiles, kProfilesText, {} ) );
    SW_REQUIRE_TRUE( BodyDataEditModelTestAccess::openText( visuals, R"(<ItemVisualCatalog><ItemVisual id="suit"><Part name="Body"><Section name="mi_cloth"/></Part></ItemVisual></ItemVisualCatalog>)", {} ) );
    const string openedShapes   = BodyDataEditModelTestAccess::syncText( shapes );
    const string openedProfiles = BodyDataEditModelTestAccess::syncText( profiles );
    const string openedVisuals  = BodyDataEditModelTestAccess::syncText( visuals );

    SW_REQUIRE_TRUE( BodyCustomizationViewModel::addAxis( shapes, hashed_string( "Bust.Lift" ) ) );
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::setJiggleValue( profiles, hashed_string( "Base" ), hashed_string( "Torso" ), "stiffness", 0.5f ) );
    BodyCustomizationViewState::SectionRow row;
    row._visual  = hashed_string( "suit" );
    row._part    = hashed_string( "Body" );
    row._section = hashed_string( "mi_cloth" );
    SW_REQUIRE_TRUE( BodyCustomizationViewModel::setSectionAlias( visuals, row, "cloth_main" ) );
    SW_REQUIRE_TRUE( shapes.isUnsaved() && profiles.isUnsaved() && visuals.isUnsaved() );

    model.revert();
    SW_EXPECT_FALSE( model.isUnsaved() );
    SW_EXPECT_EQUAL( openedShapes, BodyDataEditModelTestAccess::syncText( shapes ) );
    SW_EXPECT_EQUAL( openedProfiles, BodyDataEditModelTestAccess::syncText( profiles ) );
    SW_EXPECT_EQUAL( openedVisuals, BodyDataEditModelTestAccess::syncText( visuals ) );
}

SW_TEST_FILE_END()
