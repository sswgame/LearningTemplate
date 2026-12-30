// 지형 붓질 명령 순서(`TerrainBrushViewModel::stepStroke`) — 누름은 시작 + 적용, 끄는 동안 닿으면 적용, 놓거나 쓸 수 없으면 끝, 붓질 밖의 쓸 수 없는 프레임은 아무것도 없다.
#include "pch.h"

#include "Core/Container/EnumArray.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Viewport/Model/EditorViewportToolSubsystem.h"
#include "Editor/Viewport/Model/Gizmo/TerrainBrushViewModel.h"

#include "Engine/World/Environment/Placement/SurfaceLayerWeights.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include "Framework/TestCaseRegistration.h"
#include "Editor/Viewport/Model/Gizmo/TerrainBrush.h"
#include "Unit/Engine/World/Environment/Placement/SurfaceLayerWeightsTestAccess.h"

SW_TEST_FILE_BEGIN( TestTerrainBrushStroke )

namespace
{
    using Command = sw::editor::TerrainBrushViewModel::Command;
    using sw::editor::TerrainBrushCommandType;
    using sw::editor::TerrainBrushViewModel;
    using StrokeInput = sw::editor::TerrainBrushViewModel::StrokeInput;

    bool isType( const sw::vector<TerrainBrushViewModel::Command>& listCommand, size_t index, TerrainBrushCommandType type )
    {
        return index < listCommand.size() && listCommand[index]._type == type;
    }
} // namespace

/** @brief [TerrainBrushStrokeTest] 레이어 지우기(폴리지 밀도 지우기) — 그 레이어만 줄고 합은 1 이며, 전부였던 레이어는 바탕이 받고, 바탕 자신은 지우지 않는다 */
SW_TEST_CASE( TerrainBrushStrokeTest, EraseLayerLowersOnlyThatLayer )
{
    using sw::editor::TerrainBrush;
    sw::vector<sw::SurfaceLayerWeights> listWeight( 4 );
    listWeight[0].set( 0, 0.5f );
    listWeight[0].set( 3, 0.5f );
    listWeight[1].set( 0, 0.0f );
    listWeight[1].set( 3, 1.0f );
    const sw::vector<sw::editor::TerrainBrushSample> listSample{
        {0, 0, 1.0f},
        {1, 0, 1.0f},
        {0, 1, 1.0f}
    };
    sw::editor::TerrainBrushParams params;
    params._mode       = sw::editor::TerrainBrushMode::EraseLayer;
    params._layerIndex = 3;
    params._strength   = 0.5f;
    SW_EXPECT_TRUE( TerrainBrush::getTarget( params._mode ) == sw::editor::TerrainBrushTarget::LayerWeight );
    SW_EXPECT_TRUE( TerrainBrush::applyLayerWeight( listWeight, 2, listSample, params, 1.0f ) );
    SW_EXPECT_NEAR( 0.25f, listWeight[0].get( 3 ), 1.0e-4f );
    SW_EXPECT_NEAR( 1.0f, sw::SurfaceLayerWeightsTestAccess::getSum( listWeight[0] ), 1.0e-4f );
    SW_EXPECT_NEAR( 0.5f, listWeight[1].get( 3 ), 1.0e-4f );
    SW_EXPECT_NEAR( 0.5f, listWeight[1].get( 0 ), 1.0e-4f ); // 전부였던 레이어는 바탕이 받는다
    SW_EXPECT_NEAR( 0.0f, listWeight[2].get( 3 ), 1.0e-4f ); // 없는 레이어는 그대로다

    params._layerIndex = 0;
    SW_EXPECT_FALSE( TerrainBrush::applyLayerWeight( listWeight, 2, {
                                                                        { 0, 1, 1.0f }
    },
                                                     params, 1.0f ) );
}

SW_TEST_CASE( TerrainBrushStrokeTest, PressBeginsAndAppliesAtTheHit )
{
    TerrainBrushViewModel::StrokeInput input{};
    input._bUsable  = true;
    input._bHit     = true;
    input._bPressed = true;
    input._hit      = sw::float3{ 1.0f, 2.0f, 3.0f };
    sw::vector<TerrainBrushViewModel::Command> listCommand;
    TerrainBrushViewModel::stepStroke( input, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listCommand.size() );
    SW_EXPECT_TRUE( isType( listCommand, 0, TerrainBrushCommandType::Begin ) );
    SW_EXPECT_TRUE( isType( listCommand, 1, TerrainBrushCommandType::Apply ) );
    SW_EXPECT_NEAR( 3.0f, listCommand[1]._hit._z, 1e-6f );
}

SW_TEST_CASE( TerrainBrushStrokeTest, StrokeAppliesWhileDownAndEndsOnRelease )
{
    TerrainBrushViewModel::StrokeInput input{};
    input._bUsable    = true;
    input._bStroking  = true;
    input._bStillDown = true;
    input._bHit       = true;
    sw::vector<TerrainBrushViewModel::Command> listCommand;
    TerrainBrushViewModel::stepStroke( input, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listCommand.size() );
    SW_EXPECT_TRUE( isType( listCommand, 0, TerrainBrushCommandType::Apply ) );

    listCommand.clear();
    input._bHit = false; // 지형 밖으로 나가면 쉬기만 한다
    TerrainBrushViewModel::stepStroke( input, listCommand );
    SW_EXPECT_TRUE( listCommand.empty() );

    input._bStillDown = false;
    TerrainBrushViewModel::stepStroke( input, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listCommand.size() );
    SW_EXPECT_TRUE( isType( listCommand, 0, TerrainBrushCommandType::End ) );
}

/**
 * @brief [TerrainBrushStrokeTest] `terrain.brush` 가 모드를 열거자 이름 그대로 받고, 사용법 글의 첫 인자 칸에 적은 갈래도 모두 받는지
 * @details 사용법 글에 소문자 이름 여덟 개(`raise|lower|…`)를 적었는데 명령은 `EnumNameCache::tryParseEnum` 이라 여덟 개가 모두 거절됐다.
 */
SW_TEST_CASE( TerrainBrushStrokeTest, BrushCommandAcceptsEveryNamedMode )
{
    using sw::editor::TerrainBrushMode;
    const sw::DevCommandRegistration* pCommand = sw::editor::EditorSubsystem::getSubsystem<sw::DevCommandRegistrySubsystem>().findCommand( "terrain.brush" );
    SW_REQUIRE_TRUE( pCommand != nullptr );
    sw::editor::TerrainBrushParams&      params = sw::editor::EditorSubsystem::getSubsystem<sw::editor::EditorViewportToolSubsystem>().getTerrainBrush().getParams();
    const sw::editor::TerrainBrushParams saved  = params;
    sw::vector<sw::string>               listModeName;
    for ( const TerrainBrushMode mode : sw::EnumRange<TerrainBrushMode>{} )
    {
        listModeName.emplace_back( sw::EnumNameCache::getEnumName( mode ) );
    }
    const sw::string_view usage = pCommand->_pUsage;
    const size_t          open  = usage.find( '<' );
    const size_t          close = usage.find( '>' );
    SW_REQUIRE_TRUE( open != sw::string_view::npos && close != sw::string_view::npos );
    const sw::string_view slot = usage.substr( open + 1, close - open - 1 );
    if ( slot != "TerrainBrushMode" )
    {
        for ( const sw::string_view choice : sw::StringUtil::split( slot, "|" ) )
        {
            listModeName.emplace_back( choice );
        }
    }
    for ( const sw::string& name : listModeName )
    {
        const sw::DevCommandResult result = sw::DevCommandRegistrySubsystem::runTokens( *pCommand, sw::vector<sw::string>{ "terrain.brush", name } );
        SW_EXPECT_TRUE_MSG( result.has_value(), name.c_str() );
    }
    params = saved;
}

SW_TEST_CASE( TerrainBrushStrokeTest, UnusableViewEndsOnlyAStroke )
{
    TerrainBrushViewModel::StrokeInput input{};
    input._bPressed = true;
    sw::vector<TerrainBrushViewModel::Command> listCommand;
    TerrainBrushViewModel::stepStroke( input, listCommand );
    SW_EXPECT_TRUE( listCommand.empty() );

    input._bStroking = true;
    TerrainBrushViewModel::stepStroke( input, listCommand );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listCommand.size() );
    SW_EXPECT_TRUE( isType( listCommand, 0, TerrainBrushCommandType::End ) );
}

SW_TEST_FILE_END()
