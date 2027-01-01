#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/MeshModifierEditorSubsystem.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifier/GroupModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Modifier/LatticeModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierGPUProgram.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierParamUtil.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierStack.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/ScopedEditorScope.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMeshModifierSweep )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct MeshModifierGPUProgramTestAccess @brief `MeshModifierGPUProgram` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MeshModifierGPUProgramTestAccess
    {
        static constexpr const utf8* kGetTypeCount = "getTypeCount";

        static uint32 getTypeCount() { return test::ReflectedMethod<uint32()>::callStatic<MeshModifierGPUProgram>( kGetTypeCount ); }
    };

    /** @struct MeshModifierEditorSubsystemTestAccess @brief `MeshModifierEditorSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MeshModifierEditorSubsystemTestAccess
    {
        static constexpr const utf8* kGetUndoStack = "getUndoStack";
        static constexpr const utf8* kSetTarget = "setTarget";
        static constexpr const utf8* kSetTargetData = "setTargetData";
        static constexpr const utf8* kClearTarget = "clearTarget";

        static CommandStack&  getUndoStack( MeshModifierEditorSubsystem& self ) { return test::ReflectedMethod<CommandStack&()>::call( self, kGetUndoStack ); }
        static expected<void> setTarget( MeshModifierEditorSubsystem& self, GameObject* pObject ) { return test::ReflectedMethod<expected<void>( GameObject* )>::call( self, kSetTarget, pObject ); }
        static expected<void> setTargetData( MeshModifierEditorSubsystem& self, GameObjectHandle target, string_view meshPath, MeshAssetData sourceData ) { return test::ReflectedMethod<expected<void>( GameObjectHandle, string_view, MeshAssetData )>::call( self, kSetTargetData, target, meshPath, sourceData ); }
        static void           clearTarget( MeshModifierEditorSubsystem& self ) { test::ReflectedMethod<void()>::call( self, kClearTarget ); }
    };

    struct MeshModifierSweepTestUtil
    {
        static constexpr int32 kGridCount = 5;

        /** @brief [-1, 1] 상자를 채운 격자 메시입니다. */
        static MeshModifierMesh makeGridMesh()
        {
            MeshModifierMesh mesh;
            for ( int32 z = 0; z < kGridCount; ++z )
            {
                for ( int32 y = 0; y < kGridCount; ++y )
                {
                    for ( int32 x = 0; x < kGridCount; ++x )
                    {
                        const float32 step = 2.0f / static_cast<float32>( kGridCount - 1 );
                        mesh._listPosition.push_back( float3{ -1.0f + step * static_cast<float32>( x ), -1.0f + step * static_cast<float32>( y ), -1.0f + step * static_cast<float32>( z ) } );
                        mesh._listNormal.push_back( float3{ 0.0f, 1.0f, 0.0f } );
                        mesh._listUV.push_back( float2{ static_cast<float32>( x ) * 0.25f, static_cast<float32>( y ) * 0.25f } );
                        mesh._listColor.push_back( float4{ 1.0f, 1.0f, 1.0f, 1.0f } );
                    }
                }
            }
            return mesh;
        }

        static AABB makeGridBounds()
        {
            AABB bounds;
            bounds._min = float3{ -1.0f, -1.0f, -1.0f };
            bounds._max = float3{ 1.0f, 1.0f, 1.0f };
            return bounds;
        }

        /** @brief 격자에 맞춘 @p pID 하나짜리 스택을 만듭니다. */
        static void makeStack( MeshModifierStack& outStack, const utf8* pID )
        {
            const expected<int32> index = outStack.addModifier( pID );
            SW_REQUIRE_TRUE( index.has_value() );
            MeshModifier* pModifier = outStack.findModifier( *index );
            SW_REQUIRE_TRUE( pModifier != nullptr );
            pModifier->fitToBounds( makeGridBounds() );
        }

        static bool isSamePositions( const MeshModifierMesh& lhs, const MeshModifierMesh& rhs )
        {
            if ( lhs._listPosition.size() != rhs._listPosition.size() )
                return false;
            for ( size_t index = 0; index < lhs._listPosition.size(); ++index )
            {
                const float3 delta  = lhs._listPosition[index] - rhs._listPosition[index];
                const bool   bMoved = MathUtil::abs( delta._x ) > 1e-4f || MathUtil::abs( delta._y ) > 1e-4f || MathUtil::abs( delta._z ) > 1e-4f;
                if ( bMoved )
                    return false;
            }
            return true;
        }

        /** @brief @p pName 매개변수에 값을 넣습니다. */
        static void setParam( MeshModifier& modifier, string_view name, float32 value )
        {
            const vector<MeshModifierParamDef>& listDef = modifier.getParamDefs();
            for ( uint32 index = 0; index < static_cast<uint32>( listDef.size() ); ++index )
            {
                if ( name == listDef[index]._pName )
                {
                    modifier.setScalar( index, value );
                    modifier.onParamsChanged();
                    return;
                }
            }
            SW_REQUIRE_TRUE( false );
        }

        /** @brief @p pID 하나짜리 스택의 @p name 수 목록을 @p listNumber 로 두고 격자에 건 결과입니다. */
        static MeshModifierMesh applyNumberList( const utf8* pID, string_view name, const vector<float32>& listNumber )
        {
            MeshModifierStack stack;
            makeStack( stack, pID );
            MeshModifier* pModifier = stack.findModifier( 0 );
            uint32        index     = 0;
            const bool    bFound    = pModifier->tryGetParamIndex( name, index );
            SW_EXPECT_TRUE( bFound ); // REQUIRE 는 케이스 본문에서만 쓴다(값을 돌려주는 도우미에서는 빈 메시로 끝낸다)
            if ( bFound == false )
                return MeshModifierMesh{};
            pModifier->setNumberList( index, listNumber );
            pModifier->onParamsChanged();
            MeshModifierMesh mesh = makeGridMesh();
            stack.apply( mesh, MeshModifierEvaluation{} );
            return mesh;
        }

        static constexpr string_view kLayersParam     = "Layers";
        static constexpr string_view kLayerCurveParam = "Layer Curves";

        /** @brief 이름으로 찾은 매개변수 번호입니다. 없으면 테스트를 멈춥니다. */
        static uint32 requireParamIndex( const MeshModifier& modifier, string_view name )
        {
            uint32     index  = 0;
            const bool bFound = modifier.tryGetParamIndex( name, index );
            SW_EXPECT_TRUE( bFound );
            return index;
        }

        /** @brief 층 곡선 둘(id 1 은 높이 1, id 2 는 높이 3)과 층 @p listLayer 를 둔 조각 층 스택을 만듭니다. */
        static MeshModifier& makeSculptStack( MeshModifierStack& outStack, const vector<float32>& listLayer )
        {
            makeStack( outStack, "curvesculptlayered" );
            MeshModifier&          modifier   = *outStack.findModifier( 0 );
            const uint32           curveIndex = requireParamIndex( modifier, kLayerCurveParam );
            MeshModifierParamValue value      = modifier.getParamValue( curveIndex );
            for ( const float32 height : { 1.0f, 3.0f } )
            {
                MeshModifierCurveItem item;
                (void)item._curve.addKey( 0.0f, height, CurveInterpolation::Linear );
                (void)item._curve.addKey( 1.0f, height, CurveInterpolation::Linear );
                value._listCurve.push_back( item );
            }
            modifier.setParamValue( curveIndex, value );
            modifier.setNumberList( requireParamIndex( modifier, kLayersParam ), listLayer );
            modifier.onParamsChanged();
            return modifier;
        }

        /** @brief 패널의 목록 단추 하나(@p type)를 층 곡선 항목 @p index 에 누른 것과 같게 고칩니다. */
        static void applyCurveAction( MeshModifier& modifier, MeshModifierListActionType type, size_t index )
        {
            const uint32           curveIndex = requireParamIndex( modifier, kLayerCurveParam );
            MeshModifierParamValue value      = modifier.getParamValue( curveIndex );
            const bool             bChanged   = MeshModifierParamUtil::applyListAction( MeshModifierListAction{ type, index }, value._listCurve, modifier.getParamDefs()[curveIndex].getListLimit() );
            SW_EXPECT_TRUE( bChanged );
            modifier.setParamValue( curveIndex, value );
            modifier.onParamsChanged();
        }

        static vector<uint32> collectCurveIDs( const MeshModifier& modifier )
        {
            vector<uint32> listID;
            for ( const MeshModifierCurveItem& item : modifier.getParamValue( requireParamIndex( modifier, kLayerCurveParam ) )._listCurve )
            {
                listID.push_back( item._id );
            }
            return listID;
        }

        static MeshModifierMesh applyToGrid( const MeshModifierStack& stack )
        {
            MeshModifierMesh mesh = makeGridMesh();
            stack.apply( mesh, MeshModifierEvaluation{} );
            return mesh;
        }

        static MeshModifierMesh applySculptLayers( const vector<float32>& listLayer )
        {
            MeshModifierStack stack;
            (void)makeSculptStack( stack, listLayer );
            return applyToGrid( stack );
        }

        static bool isNear( const float3& lhs, const float3& rhs ) { return ( lhs - rhs ).getLength() < 1e-4f; }

        static bool isSameList( const vector<float32>& listLhs, const vector<float32>& listRhs ) { return listLhs.size() == listRhs.size() && std::equal( listLhs.begin(), listLhs.end(), listRhs.begin() ); }

        /** @brief 묶음 @p groupCount 개를 겹친 맨 안쪽에 2 배 Scale 을 두고 @p inoutMesh 에 겁니다. */
        static void applyNestedScale( uint32 groupCount, MeshModifierMesh& inoutMesh )
        {
            MeshModifierStack  root;
            MeshModifierStack* pStack = &root;
            for ( uint32 depth = 0; depth < groupCount; ++depth )
            {
                makeStack( *pStack, "deformable" );
                GroupModifier* pGroup = pStack->findModifier( 0 )->asGroup();
                SW_REQUIRE_TRUE( pGroup != nullptr );
                pStack = &pGroup->getStack();
            }
            makeStack( *pStack, "scale" );
            setParam( *pStack->findModifier( 0 ), "Uniform", 2.0f );
            root.apply( inoutMesh, MeshModifierEvaluation{} );
        }
    };

    /** @brief 삼각형 하나짜리 절차 메시입니다(`.mesh` 에셋 없이 세션을 시험한다). */
    MeshAssetData makeTriangleData()
    {
        MeshAssetData data;
        for ( int32 corner = 0; corner < 3; ++corner )
        {
            MeshVertex vertex{};
            vertex._arrPosition[0] = corner == 1 ? 1.0f : 0.0f;
            vertex._arrPosition[1] = corner == 2 ? 1.0f : 0.0f;
            vertex._arrPosition[2] = 0.0f;
            data._listVertex.push_back( vertex );
            data._listIndex.push_back( static_cast<uint32>( corner ) );
        }
        return data;
    }
} // namespace

// 등록된 모디파이어마다: 기본값으로 걸어도 정점 수가 그대로이고, 값이 유한하며, 같은 입력은 같은 결과다(문서가 약속한 결정성).
SW_TEST_CASE( MeshModifierSweepTest, EveryModifierIsFiniteAndDeterministic )
{
    vector<const MeshModifierRegistration*> listRegistration;
    MeshModifierRegistry::getRegistrations( listRegistration );
    SW_REQUIRE_TRUE( listRegistration.empty() == false );
    const MeshModifierEvaluation evaluation{};
    for ( const MeshModifierRegistration* pRegistration : listRegistration )
    {
        MeshModifierStack stack;
        MeshModifierSweepTestUtil::makeStack( stack, pRegistration->_pID );
        MeshModifierMesh first = MeshModifierSweepTestUtil::makeGridMesh();
        MeshModifierMesh again = first;
        const size_t     count = first.getVertexCount();
        stack.apply( first, evaluation );
        stack.apply( again, evaluation );
        StringBuilder<constant::buffer::kMax256> contextBuilder;
        contextBuilder.appendFormat( "modifier %#", pRegistration->_pID );
        const string context{ contextBuilder.view() };
        SW_EXPECT_TRUE_MSG( count == first.getVertexCount(), context.c_str() );
        SW_EXPECT_TRUE_MSG( MeshModifierSweepTestUtil::isSamePositions( first, again ), context.c_str() );
        for ( const float3& position : first._listPosition )
        {
            const bool bFinite = position.isFinite();
            SW_EXPECT_TRUE_MSG( bFinite, context.c_str() );
            if ( bFinite == false )
                break;
        }
    }
}

// 조각 층은 제 낙하 곡선을 id 로 가리킨다 — 층의 차례를 바꿔도 모양이 같고, id 를 바꾸면 모양이 바뀐다(차례로 짝지으면 앞의 둘이 어긋난다).
SW_TEST_CASE( MeshModifierSweepTest, SculptLayersPickTheirCurveByID )
{
    const MeshModifierMesh original  = MeshModifierSweepTestUtil::applySculptLayers( { 0.1f, 0.1f, 0.6f, 0.5f, 1.0f, 0.9f, 0.9f, 0.6f, 0.5f, 2.0f } );
    const MeshModifierMesh reordered = MeshModifierSweepTestUtil::applySculptLayers( { 0.9f, 0.9f, 0.6f, 0.5f, 2.0f, 0.1f, 0.1f, 0.6f, 0.5f, 1.0f } );
    const MeshModifierMesh swapped   = MeshModifierSweepTestUtil::applySculptLayers( { 0.1f, 0.1f, 0.6f, 0.5f, 2.0f, 0.9f, 0.9f, 0.6f, 0.5f, 1.0f } );
    SW_EXPECT_TRUE( original._listPosition.empty() == false );
    SW_EXPECT_TRUE( MeshModifierSweepTestUtil::isSamePositions( original, reordered ) );
    SW_EXPECT_FALSE( MeshModifierSweepTestUtil::isSamePositions( original, swapped ) );
}

// 곡선 목록의 항목을 옮기거나 복제하거나 다른 항목을 지워도 층의 모양이 같다 — 층이 자리를 들고 있으면 고른 곡선이 말없이 바뀐다.
SW_TEST_CASE( MeshModifierSweepTest, SculptLayersKeepTheirCurveWhenTheListIsEdited )
{
    using Util = MeshModifierSweepTestUtil;
    MeshModifierStack      stack;
    MeshModifier&          modifier = Util::makeSculptStack( stack, { 0.5f, 0.5f, 0.6f, 0.5f, 2.0f } ); // 층 하나가 둘째 곡선(id 2)을 쓴다
    const MeshModifierMesh original = Util::applyToGrid( stack );
    SW_EXPECT_TRUE( Util::collectCurveIDs( modifier ) == ( vector<uint32>{ 1, 2 } ) );

    Util::applyCurveAction( modifier, MeshModifierListActionType::MoveUp, 1 );
    SW_EXPECT_TRUE( Util::collectCurveIDs( modifier ) == ( vector<uint32>{ 2, 1 } ) );
    SW_EXPECT_TRUE( Util::isSamePositions( original, Util::applyToGrid( stack ) ) );

    Util::applyCurveAction( modifier, MeshModifierListActionType::Duplicate, 0 ); // 복제한 항목은 새 id 를 받는다
    SW_EXPECT_TRUE( Util::collectCurveIDs( modifier ) == ( vector<uint32>{ 2, 3, 1 } ) );
    SW_EXPECT_TRUE( Util::isSamePositions( original, Util::applyToGrid( stack ) ) );

    Util::applyCurveAction( modifier, MeshModifierListActionType::Remove, 2 );
    SW_EXPECT_TRUE( Util::collectCurveIDs( modifier ) == ( vector<uint32>{ 2, 3 } ) );
    SW_EXPECT_TRUE( Util::isSamePositions( original, Util::applyToGrid( stack ) ) );

    // 저장 문서도 id 를 그대로 둔다(자리로 다시 매기면 다시 연 층이 다른 곡선을 가리킨다)
    MeshModifierStack      loaded;
    const expected<string> stackText = stack.makeJSONText( -1 );
    SW_REQUIRE_TRUE( stackText.has_value() );
    SW_REQUIRE_TRUE( loaded.readJSONText( *stackText ) );
    SW_EXPECT_TRUE( Util::collectCurveIDs( *loaded.findModifier( 0 ) ) == ( vector<uint32>{ 2, 3 } ) );
    SW_EXPECT_TRUE( Util::isSamePositions( original, Util::applyToGrid( loaded ) ) );
}

// 쓰던 곡선을 지운 층은 공용 Shape(0)로 돌아가고, 지운 id 를 새 곡선이 다시 받아도 그 곡선을 가리키지 않는다.
SW_TEST_CASE( MeshModifierSweepTest, RemovingAUsedSculptCurveReturnsItsLayersToShape )
{
    using Util = MeshModifierSweepTestUtil;
    const MeshModifierMesh shape = Util::applySculptLayers( { 0.5f, 0.5f, 0.6f, 0.5f, 0.0f } );
    MeshModifierStack      stack;
    MeshModifier&          modifier = Util::makeSculptStack( stack, { 0.5f, 0.5f, 0.6f, 0.5f, 2.0f } );
    SW_EXPECT_FALSE( Util::isSamePositions( shape, Util::applyToGrid( stack ) ) );

    Util::applyCurveAction( modifier, MeshModifierListActionType::Remove, 1 );
    SW_EXPECT_NEAR( 0.0f, modifier.getNumberList( Util::requireParamIndex( modifier, Util::kLayersParam ) )[4], 0.0f );
    Util::applyCurveAction( modifier, MeshModifierListActionType::Duplicate, 0 );
    SW_EXPECT_TRUE( Util::collectCurveIDs( modifier ) == ( vector<uint32>{ 1, 2 } ) );
    SW_EXPECT_TRUE( Util::isSamePositions( shape, Util::applyToGrid( stack ) ) );
}

// 저장 문서로 왕복해도 같은 결과다 — 문서에 빠지는 칸이 있으면 다시 열 때 모양이 바뀐다.
SW_TEST_CASE( MeshModifierSweepTest, EveryModifierSurvivesTheDocumentRoundTrip )
{
    vector<const MeshModifierRegistration*> listRegistration;
    MeshModifierRegistry::getRegistrations( listRegistration );
    const MeshModifierEvaluation evaluation{};
    for ( const MeshModifierRegistration* pRegistration : listRegistration )
    {
        MeshModifierStack stack;
        MeshModifierSweepTestUtil::makeStack( stack, pRegistration->_pID );
        MeshModifierStack                        loaded;
        StringBuilder<constant::buffer::kMax256> contextBuilder;
        contextBuilder.appendFormat( "modifier %#", pRegistration->_pID );
        const string           context{ contextBuilder.view() };
        const expected<string> stackText = stack.makeJSONText( -1 );
        SW_REQUIRE_TRUE( stackText.has_value() );
        SW_EXPECT_TRUE_MSG( loaded.readJSONText( *stackText ), context.c_str() );
        MeshModifierMesh original = MeshModifierSweepTestUtil::makeGridMesh();
        MeshModifierMesh reread   = original;
        stack.apply( original, evaluation );
        loaded.apply( reread, evaluation );
        SW_EXPECT_TRUE_MSG( MeshModifierSweepTestUtil::isSamePositions( original, reread ), context.c_str() );
    }
}

// 곡선 매개변수는 보간마다(`CurveInterpolation` 전부) 저장 문서로 왕복한다 — 이징 키가 든 곡선은 쓰인 뒤 다시 읽히지 않았다.
SW_TEST_CASE( MeshModifierSweepTest, EveryCurveInterpolationSurvivesTheDocumentRoundTrip )
{
    MeshModifierStack stack;
    MeshModifierSweepTestUtil::makeStack( stack, "rubber" );
    MeshModifier* const pModifier  = stack.findModifier( 0 );
    uint32              paramIndex = 0;
    SW_REQUIRE_TRUE( pModifier->tryGetParamIndex( "Falloff", paramIndex ) );
    MeshModifierParamValue value = pModifier->getParamValue( paramIndex );
    value._curve._listKey.clear();
    for ( const CurveInterpolation interpolation : EnumRange<CurveInterpolation>{} )
    {
        (void)value._curve.addKey( 0.25f * static_cast<float32>( value._curve._listKey.size() ), 0.5f, interpolation );
        value._curve._listKey.back()._easing = interpolation == CurveInterpolation::Eased ? BlendCurve::BackOut : BlendCurve::Linear;
    }
    pModifier->setParamValue( paramIndex, value );

    const expected<string> text = stack.makeJSONText( -1 );
    SW_REQUIRE_TRUE( text.has_value() );
    MeshModifierStack loaded;
    SW_REQUIRE_TRUE( loaded.readJSONText( *text ) );
    const vector<FloatCurveKey>& listKey = loaded.findModifier( 0 )->getParamValue( paramIndex )._curve._listKey;
    SW_REQUIRE_EQUAL( kEnumCount<CurveInterpolation>, listKey.size() );
    for ( size_t index = 0; index < listKey.size(); ++index )
    {
        SW_EXPECT_TRUE( listKey[index]._interpolation == value._curve._listKey[index]._interpolation );
        SW_EXPECT_TRUE( listKey[index]._easing == value._curve._listKey[index]._easing );
    }
}

SW_TEST_CASE( MeshModifierSweepTest, DisabledModifierLeavesTheMeshAlone )
{
    MeshModifierStack stack;
    MeshModifierSweepTestUtil::makeStack( stack, "twist" );
    MeshModifierSweepTestUtil::setParam( *stack.findModifier( 0 ), "Angle", 90.0f );
    stack.findModifier( 0 )->setEnabled( false );
    MeshModifierMesh mesh = MeshModifierSweepTestUtil::makeGridMesh();
    stack.apply( mesh, MeshModifierEvaluation{} );
    SW_EXPECT_TRUE( MeshModifierSweepTestUtil::isSamePositions( mesh, MeshModifierSweepTestUtil::makeGridMesh() ) );
}

SW_TEST_CASE( MeshModifierSweepTest, BendWithoutAnAngleIsIdentity )
{
    MeshModifierStack stack;
    MeshModifierSweepTestUtil::makeStack( stack, "bend" );
    MeshModifierSweepTestUtil::setParam( *stack.findModifier( 0 ), "Angle", 0.0f );
    MeshModifierMesh mesh = MeshModifierSweepTestUtil::makeGridMesh();
    stack.apply( mesh, MeshModifierEvaluation{} );
    SW_EXPECT_TRUE( MeshModifierSweepTestUtil::isSamePositions( mesh, MeshModifierSweepTestUtil::makeGridMesh() ) );
}

// 항등 격자는 상자 안팎의 점을 모두 그대로 두고(베른슈타인 기저의 선형 정밀도), 옮긴 모서리는 삼선형 가중치만큼 끈다.
SW_TEST_CASE( MeshModifierSweepTest, LatticeKeepsIdentityAndDragsByTheTrilinearWeight )
{
    MeshModifierStack identity;
    MeshModifierSweepTestUtil::makeStack( identity, "ffd3" );
    AABB innerBox;
    innerBox._min = float3{ -0.5f, -0.5f, -0.5f };
    innerBox._max = float3{ 0.5f, 0.5f, 0.5f };
    identity.findModifier( 0 )->fitToBounds( innerBox ); // 격자 메시의 바깥 점은 상자 밖이다
    SW_EXPECT_TRUE( MeshModifierSweepTestUtil::isSamePositions( MeshModifierSweepTestUtil::applyToGrid( identity ), MeshModifierSweepTestUtil::makeGridMesh() ) );

    MeshModifierStack corner;
    MeshModifierSweepTestUtil::makeStack( corner, "ffd2" );
    LatticeModifier* const pLattice = corner.findModifier( 0 )->asLattice();
    SW_REQUIRE_TRUE( pLattice != nullptr );
    pLattice->moveControlPoints( { pLattice->getControlPointCount() - 1 }, float3{ 0.0f, 1.0f, 0.0f }, false, 0 ); // 모서리 (1,1,1)
    const MeshModifierMesh mesh = MeshModifierSweepTestUtil::applyToGrid( corner );
    SW_EXPECT_TRUE( MeshModifierSweepTestUtil::isNear( mesh._listPosition[62], float3{ 0.0f, 0.25f, 0.0f } ) ); // 원점: 가중치 1/8 × 상자 높이 2
}

// 범위 시각화 종류는 선언이 적는다(`withRange`) — 이름 · 힌트 글로 짐작하지 않는다. 값 종류와 맞지 않는 종류는 선언이 받지 않는다.
SW_TEST_CASE( MeshModifierSweepTest, RangeTypeIsDeclaredNotGuessed )
{
    MeshModifierStack stack;
    MeshModifierSweepTestUtil::makeStack( stack, "bend" );
    vector<ModifierRangeType> listType;
    for ( const MeshModifierParamDef& def : stack.findModifier( 0 )->getParamDefs() )
    {
        listType.push_back( def._rangeType );
    }
    SW_EXPECT_TRUE( VectorUtil::contains( listType, ModifierRangeType::Direction ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listType, ModifierRangeType::LowerLimit ) );
    SW_EXPECT_TRUE( VectorUtil::contains( listType, ModifierRangeType::UpperLimit ) );

    const MeshModifierParamDef named{
        "Radius",
        MeshModifierParamType::Float,
        { 0.0f, 1.0f },
        float3{ 0.0f, 0.0f, 0.0f }
    };
    SW_EXPECT_TRUE( named._rangeType == ModifierRangeType::None );                          // 이름이 `Radius` 여도 선언하지 않으면 그리지 않는다
    SW_EXPECT_FALSE( named.withRange( ModifierRangeType::Center ).hasAcceptedRangeType() ); // 중심은 Vector3 다
    SW_EXPECT_TRUE( named.withRange( ModifierRangeType::Radius ).hasAcceptedRangeType() );
}

// 비틀기는 주축을 도는 회전이라 주축 좌표와 축에서의 거리가 그대로다.
SW_TEST_CASE( MeshModifierSweepTest, TwistKeepsHeightAndRadius )
{
    MeshModifierStack stack;
    MeshModifierSweepTestUtil::makeStack( stack, "twist" );
    MeshModifierSweepTestUtil::setParam( *stack.findModifier( 0 ), "Angle", 90.0f );
    const MeshModifierMesh original = MeshModifierSweepTestUtil::makeGridMesh();
    MeshModifierMesh       mesh     = original;
    stack.apply( mesh, MeshModifierEvaluation{} );
    SW_EXPECT_FALSE( MeshModifierSweepTestUtil::isSamePositions( mesh, original ) );
    for ( size_t index = 0; index < mesh._listPosition.size(); ++index )
    {
        const float3& before       = original._listPosition[index];
        const float3& after        = mesh._listPosition[index];
        const float32 radiusBefore = MathUtil::sqrt( before._x * before._x + before._z * before._z );
        const float32 radiusAfter  = MathUtil::sqrt( after._x * after._x + after._z * after._z );
        SW_EXPECT_TRUE( MathUtil::abs( before._y - after._y ) < 1e-3f );
        SW_EXPECT_TRUE( MathUtil::abs( radiusBefore - radiusAfter ) < 1e-3f );
    }
}

// 충돌 도형 셋의 밀어내기 값(손으로 센 값). 식은 mesh_modifier_math.hlsli 가 GPU 와 함께 들어, 공유 식이 옛 CPU 식과 같은지 여기서 본다.
// 격자 번호 = x + 5y + 25z 라 원점은 62, (0.5, 0, 0) 은 63 이다.
SW_TEST_CASE( MeshModifierSweepTest, CollisionDeformPushesOutOfEachShape )
{
    const MeshModifierMesh original = MeshModifierSweepTestUtil::makeGridMesh();
    // 반지름 2 구: 격자는 모두 안(가장 먼 꼭짓점이 √3)이라 겉면으로 나가고, 중심과 겹친 원점은 +Y 로 간다
    const MeshModifierMesh sphere = MeshModifierSweepTestUtil::applyNumberList( "collisiondeform", "Colliders", { 0.0f, 0.0f, 0.0f, 0.0f, 2.0f, 0.0f, 0.0f } );
    for ( const float3& position : sphere._listPosition )
    {
        SW_EXPECT_TRUE( MathUtil::abs( position.getLength() - 2.0f ) < 1e-4f );
    }
    SW_EXPECT_TRUE( MeshModifierSweepTestUtil::isNear( sphere._listPosition[62], float3{ 0.0f, 2.0f, 0.0f } ) );
    // 반 크기 0.5 상자: 안에 든 점은 원점뿐이다. 세 축 깊이가 같아 첫 축(X)의 + 면으로 가고, 면 위의 점(0.5, 0, 0)은 밖이라 그대로다
    const MeshModifierMesh box = MeshModifierSweepTestUtil::applyNumberList( "collisiondeform", "Colliders", { 1.0f, 0.0f, 0.0f, 0.0f, 0.5f, 0.5f, 0.5f } );
    SW_EXPECT_TRUE( MeshModifierSweepTestUtil::isNear( box._listPosition[62], float3{ 0.5f, 0.0f, 0.0f } ) );
    SW_EXPECT_TRUE( MeshModifierSweepTestUtil::isNear( box._listPosition[63], original._listPosition[63] ) );
    // +Y 법선 평면: 아래 점은 y = 0 으로 오르고 x · z 는 그대로다
    const MeshModifierMesh plane = MeshModifierSweepTestUtil::applyNumberList( "collisiondeform", "Colliders", { 2.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f } );
    for ( size_t index = 0; index < plane._listPosition.size(); ++index )
    {
        const float3& before = original._listPosition[index];
        const float3  lifted{ before._x, MathUtil::max( before._y, 0.0f ), before._z };
        SW_EXPECT_TRUE( MeshModifierSweepTestUtil::isNear( plane._listPosition[index], lifted ) );
    }
}

// GPU 종류 번호는 등록이 정한다: 번호마다 등록이 정확히 하나이고(셰이더 switch 가 번호로 가른다), 만든 모디파이어가 그 번호를 들며,
// supportsGPU 를 재정의한 모디파이어(Displace Limits)도 번호가 있다(없으면 make 가 조용히 CPU 로 떨어진다).
// 묶음(카테고리 Group — Deformable · World Warp)은 제 기록 없이 하위 스택을 잇는 것이라 번호가 없다.
SW_TEST_CASE( MeshModifierSweepTest, GPUTypesAreClaimedOncePerRegistration )
{
    vector<const MeshModifierRegistration*> listRegistration;
    MeshModifierRegistry::getRegistrations( listRegistration );
    vector<uint32> listClaimCount( MeshModifierGPUProgramTestAccess::getTypeCount(), 0u );
    for ( const MeshModifierRegistration* pRegistration : listRegistration )
    {
        const unique_ptr<MeshModifier> modifier = MeshModifierRegistry::create( pRegistration->_pID );
        SW_REQUIRE_TRUE( modifier != nullptr );
        const optional<uint32> type = modifier->getGPUType();
        SW_EXPECT_TRUE_MSG( type.has_value() == pRegistration->_gpuType.has_value(), pRegistration->_pID );
        const bool bGroup = string_view( pRegistration->_pCategory ) == "Group";
        if ( modifier->supportsGPU() && bGroup == false )
            SW_EXPECT_TRUE_MSG( type.has_value(), pRegistration->_pID );
        if ( pRegistration->_gpuType.has_value() )
        {
            const bool bInRange = *pRegistration->_gpuType < listClaimCount.size();
            SW_EXPECT_TRUE_MSG( bInRange, pRegistration->_pID );
            if ( bInRange )
                ++listClaimCount[*pRegistration->_gpuType];
        }
    }
    for ( const uint32 claimCount : listClaimCount )
    {
        SW_EXPECT_EQUAL( 1u, claimCount );
    }
}

// 충돌점 하나(반경 1 · 세기 1 · 감쇠 0 → 지수 1): 이동 = 방향 × (1 - d / 반경). 반경 밖은 그대로다.
SW_TEST_CASE( MeshModifierSweepTest, HitDeformFallsOffWithDistance )
{
    const MeshModifierMesh original = MeshModifierSweepTestUtil::makeGridMesh();
    const MeshModifierMesh mesh     = MeshModifierSweepTestUtil::applyNumberList( "hitdeform", "Hits", { 0.0f, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 1.0f, 1.0f, 0.0f } );
    SW_EXPECT_TRUE( MeshModifierSweepTestUtil::isNear( mesh._listPosition[62], float3{ 0.0f, -1.0f, 0.0f } ) );
    SW_EXPECT_TRUE( MeshModifierSweepTestUtil::isNear( mesh._listPosition[63], float3{ 0.5f, -0.5f, 0.0f } ) );
    SW_EXPECT_TRUE( MeshModifierSweepTestUtil::isNear( mesh._listPosition[0], original._listPosition[0] ) );
}

// 묶음 깊이 상한: 상한만큼 겹친 묶음 안의 Scale 은 걸리고, 한 단계 더 깊으면 하위를 걸지 않는다(저를 가리키는 워프가 끝없이 돌지 않는다).
SW_TEST_CASE( MeshModifierSweepTest, NestedGroupsStopAtTheDepthLimit )
{
    const MeshModifierMesh original = MeshModifierSweepTestUtil::makeGridMesh();
    const uint32           limit    = MeshModifier::kGroupDepthLimits._maxDepth;
    MeshModifierMesh       atLimit  = original;
    MeshModifierMesh       beyond   = original;
    MeshModifierSweepTestUtil::applyNestedScale( limit, atLimit );
    SW_EXPECT_LOG( "MeshModifier.NestingTooDeep" ); // 한도를 넘은 묶음은 오류 로그를 남기고 걸지 않는다
    MeshModifierSweepTestUtil::applyNestedScale( limit + 1, beyond );
    SW_EXPECT_FALSE( MeshModifierSweepTestUtil::isSamePositions( atLimit, original ) );
    SW_EXPECT_TRUE( MeshModifierSweepTestUtil::isSamePositions( beyond, original ) );
}

/** @brief [MeshModifierEditorSubsystemTest] 저장하지 않은 스택이 있으면 대상을 바꾸지 않는다 — 세션이 거절하고 스택 · 대상이 그대로다(패널 버튼 밖의 길이 편집을 지우지 않는다, 감사 G-12) */
SW_TEST_CASE( MeshModifierEditorSubsystemTest, SetTargetRefusesWhenUnsaved )
{
    MeshModifierEditorSubsystem session;
    SW_REQUIRE_TRUE( MeshModifierEditorSubsystemTestAccess::setTargetData( session, GameObjectHandle{}, "test/procedural_a.mesh", makeTriangleData() ).has_value() );
    SW_EXPECT_FALSE( session.isStackUnsaved() );
    session.applyEdit( [&session]()
    { SW_EXPECT_TRUE( session.getStack().addModifier( "twist" ).has_value() ); } );
    SW_REQUIRE_TRUE( session.isStackUnsaved() );

    const expected<void> refused = MeshModifierEditorSubsystemTestAccess::setTargetData( session, GameObjectHandle{}, "test/procedural_b.mesh", makeTriangleData() );
    SW_REQUIRE_FALSE( refused.has_value() );
    SW_EXPECT_TRUE( refused.error().type() == Error::Type::AlreadyExists );
    SW_EXPECT_EQUAL( string( "test/procedural_a.mesh" ), session.getMeshPath() );
    SW_EXPECT_EQUAL( 1, session.getStack().getModifierCount() );
    SW_EXPECT_TRUE( MeshModifierEditorSubsystemTestAccess::getUndoStack( session ).canUndo() );
    SW_EXPECT_FALSE( MeshModifierEditorSubsystemTestAccess::setTarget( session, nullptr ).has_value() ); // 대상 고르기도 같은 거절이다
    SW_EXPECT_EQUAL( 1, session.getStack().getModifierCount() );
}

/** @brief [MeshModifierEditorSubsystemTest] 새 편집기 상태는 미리보기 재생을 끄고 시간을 0 으로 둔다 — 남으면 다음 시나리오의 미리보기가 앞 단계의 시간에서 움직인다 */
SW_TEST_CASE( MeshModifierEditorSubsystemTest, ResetToFreshEditorStopsThePreview )
{
    MeshModifierEditorSubsystem session;
    session.setPreviewPlaying( true );
    session.setPreviewTime( 1.5f );

    session.resetToFreshEditor();

    SW_EXPECT_FALSE( session.isPreviewPlaying() );
    SW_EXPECT_EQUAL( 0.0f, session.getPreviewTime() );
}

/** @brief [MeshModifierEditorSubsystemTest] 곁의 사이드카를 읽지 못하면 대상을 잡지 않는다 — 빈 스택을 저장된 상태로 두면 다음 저장이 그 문서를 덮는다 */
SW_TEST_CASE( MeshModifierEditorSubsystemTest, UnreadableSidecarRefusesTheTarget )
{
    SW_EXPECT_LOG( "JSON.ParseError" ); // 고치다 만 사이드카를 읽는다
    const AbsolutePath folder      = AssetPaths::getScratchFolderPath().join( "meshmod_broken_sidecar" );
    const AbsolutePath sidecarPath = folder.join( "cube.modifiers.json" );
    const string       brokenText  = "{ \"version\": 0, \"modifiers\": [ "; // 사람이 고치다 만 문서
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sidecarPath, brokenText ).has_value() );

    MeshModifierEditorSubsystem session;
    const expected<void>        picked = MeshModifierEditorSubsystemTestAccess::setTargetData( session, GameObjectHandle{}, "scratch/meshmod_broken_sidecar/cube.mesh", makeTriangleData() );
    SW_EXPECT_FALSE( picked.has_value() );
    SW_EXPECT_FALSE( session.hasTarget() );
    SW_EXPECT_FALSE( session.isStackUnsaved() );
    string onDisk;
    SW_EXPECT_TRUE( FileUtil::readTextFile( sidecarPath, onDisk ).has_value() );
    SW_EXPECT_EQUAL( brokenText, onDisk );
    (void)FileUtil::removeFolder( folder );
}

/** @brief [MeshModifierEditorSubsystemTest] 미저장 판정은 비교 결과를 들고 있어도 스택이 바뀌는 길(편집 · 되돌리기 · 다시 하기 · 저장 상태로 돌리기)마다 새로 본다(감사 E-9 — 그리기마다 직렬화하지 않는다) */
SW_TEST_CASE( MeshModifierEditorSubsystemTest, UnsavedFlagFollowsEveryStackChange )
{
    MeshModifierEditorSubsystem session;
    SW_REQUIRE_TRUE( MeshModifierEditorSubsystemTestAccess::setTargetData( session, GameObjectHandle{}, "test/procedural_c.mesh", makeTriangleData() ).has_value() );
    SW_EXPECT_FALSE( session.isStackUnsaved() );
    SW_EXPECT_FALSE( session.isStackUnsaved() ); // 들고 있는 결과
    session.applyEdit( [&session]()
    { SW_EXPECT_TRUE( session.getStack().addModifier( "twist" ).has_value() ); } );
    SW_EXPECT_TRUE( session.isStackUnsaved() );
    SW_REQUIRE_TRUE( MeshModifierEditorSubsystemTestAccess::getUndoStack( session ).undo() );
    SW_EXPECT_FALSE( session.isStackUnsaved() );
    SW_REQUIRE_TRUE( MeshModifierEditorSubsystemTestAccess::getUndoStack( session ).redo() );
    SW_EXPECT_TRUE( session.isStackUnsaved() );
    session.revertStackToSaved();
    SW_EXPECT_FALSE( session.isStackUnsaved() );
    SW_EXPECT_EQUAL( 0, session.getStack().getModifierCount() );
    MeshModifierEditorSubsystemTestAccess::clearTarget( session );
    SW_EXPECT_FALSE( session.isStackUnsaved() );
}

/** @brief [MeshModifierEditorSubsystemTest] 위젯을 끄는 동안 쥔 편집도 미저장이다 — 단계가 오르기 전이라고 대상을 바꾸면 그 편집이 사라진다 */
SW_TEST_CASE( MeshModifierEditorSubsystemTest, HeldEditIsUnsaved )
{
    MeshModifierEditorSubsystem session;
    SW_REQUIRE_TRUE( MeshModifierEditorSubsystemTestAccess::setTargetData( session, GameObjectHandle{}, "test/procedural_d.mesh", makeTriangleData() ).has_value() );
    EditInteraction interaction = EditInteraction::Continuous;
    session.bindWidgetInteraction( SW_DELEGATE_LAMBDA( Delegate<EditInteraction()>, [&interaction]()
    { return interaction; } ) );
    session.applyEdit( [&session]()
    { SW_EXPECT_TRUE( session.getStack().addModifier( "twist" ).has_value() ); } );
    SW_EXPECT_FALSE( MeshModifierEditorSubsystemTestAccess::getUndoStack( session ).canUndo() );
    SW_EXPECT_TRUE( session.isStackUnsaved() );
    SW_EXPECT_FALSE( MeshModifierEditorSubsystemTestAccess::setTargetData( session, GameObjectHandle{}, "test/procedural_e.mesh", makeTriangleData() ).has_value() );
    SW_EXPECT_EQUAL( 1, session.getStack().getModifierCount() );

    interaction = EditInteraction::Commit;
    session.flushEdit();
    SW_EXPECT_TRUE( session.isStackUnsaved() );
    SW_REQUIRE_TRUE( MeshModifierEditorSubsystemTestAccess::getUndoStack( session ).undo() );
    SW_EXPECT_FALSE( session.isStackUnsaved() );
    SW_EXPECT_EQUAL( 0, session.getStack().getModifierCount() );
}

/** @brief [MeshModifierEditorSubsystemTest] 다시 읽은 사이드카가 저장 지점이자 저장한 글이 된다. 읽을 사이드카가 없으면 단계도 미저장도 남기지 않는다 */
SW_TEST_CASE( MeshModifierEditorSubsystemTest, ReloadMovesTheSavePoint )
{
    const AbsolutePath folder      = AssetPaths::getScratchFolderPath().join( "meshmod_reload_sidecar" );
    const AbsolutePath sidecarPath = folder.join( "cube.modifiers.json" );
    (void)FileUtil::removeFolder( folder ); // 앞 실행이 남긴 사이드카를 읽지 않는다
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );

    MeshModifierEditorSubsystem session;
    SW_REQUIRE_TRUE( MeshModifierEditorSubsystemTestAccess::setTargetData( session, GameObjectHandle{}, "scratch/meshmod_reload_sidecar/cube.mesh", makeTriangleData() ).has_value() );
    SW_EXPECT_FALSE( session.reloadSidecar() );
    SW_EXPECT_FALSE( session.isStackUnsaved() );
    SW_EXPECT_FALSE( MeshModifierEditorSubsystemTestAccess::getUndoStack( session ).canUndo() );

    session.applyEdit( [&session]()
    { SW_EXPECT_TRUE( session.getStack().addModifier( "twist" ).has_value() ); } );
    const expected<string> oneModifierText = session.tryMakeSidecarText();
    SW_REQUIRE_TRUE( oneModifierText.has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( sidecarPath, *oneModifierText ).has_value() );
    session.applyEdit( [&session]()
    { SW_EXPECT_TRUE( session.getStack().addModifier( "bend" ).has_value() ); } );

    SW_REQUIRE_TRUE( session.reloadSidecar() );
    SW_EXPECT_FALSE( session.isStackUnsaved() );
    SW_EXPECT_EQUAL( 1, session.getStack().getModifierCount() );
    SW_REQUIRE_TRUE( MeshModifierEditorSubsystemTestAccess::getUndoStack( session ).undo() );
    SW_EXPECT_TRUE( session.isStackUnsaved() );
    SW_EXPECT_EQUAL( 2, session.getStack().getModifierCount() );
    session.revertStackToSaved();
    SW_EXPECT_FALSE( session.isStackUnsaved() );
    SW_EXPECT_EQUAL( 1, session.getStack().getModifierCount() );
    (void)FileUtil::removeFolder( folder );
}

/** @brief [MeshModifierEditorSubsystemTest] 색을 칠하는 스택의 GPU 미리보기는 갱신마다 새 메시를 만들지 않는다 — 같은 동적 메시의 정점 벌만 바뀌고 내용 번호(모프 레스트)는 그대로다 */
SW_TEST_CASE( MeshModifierEditorSubsystemTest, PaintedGPUPreviewKeepsOneMesh )
{
    SubsystemCollection scope;
    SceneSubsystem      sceneManager;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    const ScopedEditorScope  scopedEditor( scope );
    GameObjectManager* const pObjects = Scene::findObjectManager( sceneManager.createEmptyActiveScene( "Edit" ) );
    SW_REQUIRE_NOT_NULL( pObjects );
    GameObject* const pObject = pObjects->createGameObject( hashed_string( "Painted" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    MeshComponent* const pMeshComp = pObject->addComponent<MeshComponent>();
    SW_REQUIRE_NOT_NULL( pMeshComp );
    const shared_ptr<Mesh> original = Mesh::create( MeshCPUAccess::Keep );
    SW_REQUIRE_TRUE( original->setGeometry( makeTriangleData()._listVertex, vector<uint32>{ 0, 1, 2 } ) );
    pMeshComp->setMesh( original );

    MeshModifierEditorSubsystem session;
    SW_REQUIRE_TRUE( MeshModifierEditorSubsystemTestAccess::setTargetData( session, pObject->getHandle(), "test/procedural_paint.mesh", makeTriangleData() ).has_value() );
    session.applyEdit( [&session]()
    { SW_EXPECT_TRUE( session.getStack().addModifier( "paint" ).has_value() ); } );
    session.refreshPreview();
    SW_REQUIRE_TRUE( session.isGPUPreviewActive() );
    const shared_ptr<Mesh> preview = pMeshComp->getMesh();
    SW_REQUIRE_TRUE( preview != original && preview->isDynamic() && preview->isGPUMorphEnabled() );
    // 동적이지만 천이 아니다 — 켜지면 모프 풀이 변형 프로그램 대신 이웃 삼각형 표를 올려 모디파이어가 화면에서 사라진다.
    SW_EXPECT_FALSE( preview->isGPUNormalRebuild() );
    const IdentityToken                         contentID = preview->getContentID();
    const shared_ptr<const MeshDynamicVertices> pFirst    = preview->getDynamicVertices();

    session.applyEdit( []() {} ); // 같은 스택을 다시 건다(끌기의 다음 갱신)
    session.refreshPreview();
    SW_EXPECT_TRUE( pMeshComp->getMesh() == preview );
    SW_EXPECT_TRUE( preview->getDynamicVertices() != pFirst );
    SW_EXPECT_TRUE( preview->getContentID() == contentID );
    MeshModifierEditorSubsystemTestAccess::clearTarget( session );
    SW_EXPECT_TRUE( pMeshComp->getMesh() == original );
}

// 항목 연산은 원소 1 개 목록과 숫자 표(행 = 원소 stride 개)가 한 벌이다 — 행 단위로도 범위 · 상한 · 순서가 같다.
SW_TEST_CASE( MeshModifierParamEditTest, ListActionWorksOnWholeRows )
{
    using Edit = MeshModifierParamUtil;
    using Util = MeshModifierSweepTestUtil;
    vector<float32> list{ 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f }; // 행 3 개(stride 2)
    SW_EXPECT_TRUE( Edit::applyListAction( { MeshModifierListActionType::MoveUp, 1 }, list, Edit::kUnlimitedCount, 2 ) );
    SW_EXPECT_TRUE( Util::isSameList( list, { 3.0f, 4.0f, 1.0f, 2.0f, 5.0f, 6.0f } ) );
    SW_EXPECT_TRUE( Edit::applyListAction( { MeshModifierListActionType::MoveDown, 1 }, list, Edit::kUnlimitedCount, 2 ) );
    SW_EXPECT_TRUE( Util::isSameList( list, { 3.0f, 4.0f, 5.0f, 6.0f, 1.0f, 2.0f } ) );
    SW_EXPECT_FALSE( Edit::applyListAction( { MeshModifierListActionType::MoveDown, 2 }, list, Edit::kUnlimitedCount, 2 ) ); // 마지막 행
    SW_EXPECT_TRUE( Edit::applyListAction( { MeshModifierListActionType::Duplicate, 0 }, list, Edit::kUnlimitedCount, 2 ) );
    SW_EXPECT_TRUE( Util::isSameList( list, { 3.0f, 4.0f, 3.0f, 4.0f, 5.0f, 6.0f, 1.0f, 2.0f } ) );
    SW_EXPECT_FALSE( Edit::applyListAction( { MeshModifierListActionType::Duplicate, 0 }, list, 4, 2 ) ); // 행 4 개로 상한에 찼다
    SW_EXPECT_TRUE( Edit::applyListAction( { MeshModifierListActionType::Remove, 1 }, list, Edit::kUnlimitedCount, 2 ) );
    SW_EXPECT_TRUE( Util::isSameList( list, { 3.0f, 4.0f, 5.0f, 6.0f, 1.0f, 2.0f } ) );
    SW_EXPECT_FALSE( Edit::applyListAction( { MeshModifierListActionType::Remove, 3 }, list, Edit::kUnlimitedCount, 2 ) ); // 범위 밖
    SW_EXPECT_EQUAL( size_t{ 6 }, list.size() );
}

// 선언의 항목 원소 수가 0 이어도 1 로 본다 — 읽는 곳(패널 · 저장 · GPU 싣기)이 `getSafeStride` 한 곳을 쓴다.
SW_TEST_CASE( MeshModifierParamEditTest, SafeStrideTreatsZeroAsOne )
{
    MeshModifierParamDef def{ "List", MeshModifierParamType::NumberList, MeshModifierParamRange{}, float3{} };
    def._stride = 0;
    SW_EXPECT_EQUAL( 1u, def.getSafeStride() );
    def._stride = 5;
    SW_EXPECT_EQUAL( 5u, def.getSafeStride() );
}

// 구역 차례는 처음 나온 순서이고 구역 없는 매개변수가 있으면 빈 글이 맨 앞이다. 같은 이름은 글의 주소가 달라도(다른 버퍼의 같은 글) 한 구역이고,
// 낸 이름은 선언의 글을 그대로 가리켜 '\0' 으로 끝난다(패널이 위젯에 그대로 넘긴다).
SW_TEST_CASE( MeshModifierParamEditTest, GroupOrderKeepsFirstSeenOrderAndMergesSameText )
{
    const utf8                   arrShapeCopy[] = "Shape"; // 리터럴 "Shape" 와 글은 같고 주소는 다르다
    vector<MeshModifierParamDef> listDef( 5, MeshModifierParamDef{ "Value", MeshModifierParamType::Float, MeshModifierParamRange{}, float3{} } );
    listDef[0]._pGroup = "Falloff";
    listDef[1]._pGroup = "Shape";
    listDef[2]._pGroup = nullptr;
    listDef[3]._pGroup = arrShapeCopy;
    listDef[4]._pGroup = "";
    vector<const utf8*> listGroup{ "stale" };
    MeshModifierParamUtil::makeGroupOrder( listDef, listGroup );
    SW_REQUIRE_TRUE( listGroup.size() == 3 );
    SW_EXPECT_TRUE( string_view( listGroup[0] ).empty() );
    SW_EXPECT_TRUE( listGroup[1] == listDef[0]._pGroup );
    SW_EXPECT_TRUE( listGroup[2] == listDef[1]._pGroup );
    SW_EXPECT_TRUE( MeshModifierParamUtil::isInGroup( listDef[3], listGroup[2] ) );
    SW_EXPECT_TRUE( MeshModifierParamUtil::isInGroup( listDef[2], listGroup[0] ) );
}

SW_TEST_FILE_END()
