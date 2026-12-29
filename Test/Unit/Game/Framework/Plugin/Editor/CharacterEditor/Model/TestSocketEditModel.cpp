#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditInteraction.h"

#include "Engine/World/Character/Fit/AppearanceGeometry.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/SocketEditModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Math/MatrixTestCompare.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSocketEditModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct SocketEditModelTestAccess @brief `SocketEditModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SocketEditModelTestAccess
    {
        static constexpr const utf8* kSocketsField = "_sockets";
        static constexpr const utf8* kLoadFromDetachedText = "loadFromDetachedText";

        static string saveToString( const SocketEditModel& self ) { return test::ReflectedFieldRead::readReference<SocketSet>( self, kSocketsField ).saveToString(); }
        static bool   loadFromDetachedText( SocketEditModel& self, string_view xmlText, string_view sourceName ) { return test::ReflectedMethod<bool( string_view, string_view )>::call( self, kLoadFromDetachedText, xmlText, sourceName ); }
    };

    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    struct SocketEditModelTestUtil
    {
        /** @brief root → hand 뼈 배열입니다. hand 는 위로 1 m, y 축으로 90 도 돌아 있다. */
        static CharacterBoneArray makeBones()
        {
            CharacterBoneArray bones;
            const int32        root = bones.addBone( hashed_string( "root" ), -1, float4x4::Identity ).value();
            const float4x4     hand = float4x4::makeTrs( float3{ 0.0f, 1.0f, 0.0f }, quaternion::makeFromYawPitchRoll( float3{ 0.0f, MathUtil::kPi * 0.5f, 0.0f } ), float3{ 1.0f } );
            (void)bones.addBone( hashed_string( "hand" ), root, hand );
            bones.computeModelTransforms();
            return bones;
        }

        /** @brief hand 를 부모로 한 소켓 grip 하나가 든 모델입니다. */
        static void addGrip( SocketEditModel& model )
        {
            SW_REQUIRE_TRUE( model.addSocket( hashed_string( "grip" ), hashed_string( "hand" ), hashed_string{} ).has_value() );
        }
    };
    using Util = SocketEditModelTestUtil;
} // namespace

// 기즈모가 놓은 유닛 자리를 부모 본 기준 로컬로 되돌리면, 런타임 계산(로컬 × 부모)이 같은 자리를 낸다.
SW_TEST_CASE( SocketEditModelTest, UnitTransformRoundTripsThroughTheParentBone )
{
    const CharacterBoneArray bones = Util::makeBones();
    CommandStack             modelStack{ kTestLimit };
    SocketEditModel          model{ modelStack };
    Util::addGrip( model );
    const SocketDef* pGrip = model.findSocket( hashed_string( "grip" ) );
    SW_REQUIRE_NOT_NULL( pGrip );
    float4x4 parentUnit{};
    SW_REQUIRE_TRUE( model.getSockets().tryComputeParentTransform( *pGrip, bones, parentUnit ) );
    SW_EXPECT_TRUE( test::MatrixTestCompare::isNear( parentUnit, bones._listModel[1], 1.0e-4f ) );

    const float4x4 target = float4x4::makeTrs( float3{ 0.3f, 1.2f, -0.4f }, quaternion::makeFromYawPitchRoll( float3{ 0.2f, 0.1f, 0.0f } ), float3{ 1.0f } );
    SW_REQUIRE_TRUE( model.setUnitTransform( hashed_string( "grip" ), target, parentUnit ).has_value() );
    pGrip = model.findSocket( hashed_string( "grip" ) );
    float4x4 unit{};
    SW_REQUIRE_TRUE( model.getSockets().tryComputeSocketTransform( *pGrip, bones, unit ) );
    SW_EXPECT_TRUE( test::MatrixTestCompare::isNear( unit, target, 1.0e-4f ) );
    // 크기는 그대로라 적지 않는다(적은 칸만 저장한다). 위치 · 회전은 적는다.
    SW_EXPECT_TRUE( EnumUtil::hasAnyFlag( pGrip->_fieldMask, SocketFieldBit::Translation ) );
    SW_EXPECT_TRUE( EnumUtil::hasAnyFlag( pGrip->_fieldMask, SocketFieldBit::Rotation ) );
}

// 기즈모 끌기 한 번(프레임마다 편집)은 되돌리기 한 단계다 — 끄는 동안은 쥐고, 놓은 뒤 `flushEdit` 가 한 단계로 올린다.
SW_TEST_CASE( SocketEditModelTest, GizmoDragIsOneUndoStep )
{
    const CharacterBoneArray bones = Util::makeBones();
    CommandStack             modelStack{ kTestLimit };
    EditInteraction          interaction{ EditInteraction::Commit }; // 창의 읽기 함수 자리 — 기즈모를 끄는 중인지
    SocketEditModel          model{ modelStack, SW_DELEGATE_LAMBDA( SocketEditModel::InteractionDelegate, [&interaction]()
             { return interaction; } ) };
    Util::addGrip( model );
    const float3 before = model.findSocket( hashed_string( "grip" ) )->_translation;
    interaction         = EditInteraction::Continuous; // 기즈모를 잡았다
    for ( uint32 step = 1; step <= 5; ++step )
    {
        const float4x4 target = float4x4::makeTrs( float3{ 0.1f * static_cast<float32>( step ), 1.0f, 0.0f }, quaternion::Identity, float3{ 1.0f } );
        SW_REQUIRE_TRUE( model.setUnitTransform( hashed_string( "grip" ), target, bones._listModel[1] ).has_value() );
        model.flushEdit(); // 창은 그리기마다 부른다 — 끄는 동안은 올리지 않는다
    }
    SW_EXPECT_EQUAL( size_t{ 1 }, modelStack.getCommandCount() ); // 소켓 더하기만 올랐다
    SW_EXPECT_FALSE( modelStack.undo() );                         // 쥔 동안은 되돌리기를 거절한다
    interaction = EditInteraction::Commit;                        // 놓았다
    model.flushEdit();
    SW_EXPECT_EQUAL( size_t{ 2 }, modelStack.getCommandCount() );
    SW_EXPECT_TRUE( model.isUnsaved() );
    SW_REQUIRE_TRUE( modelStack.undo() );
    const float3 after = model.findSocket( hashed_string( "grip" ) )->_translation;
    SW_EXPECT_TRUE( ( after - before ).getLength() < 1.0e-5f );
    // 소켓을 더한 단계만 남았다 — 한 번 더 되돌리면 소켓이 없다.
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_TRUE( model.findSocket( hashed_string( "grip" ) ) == nullptr );
}

// 없는 소켓은 표를 바꾸지 않고 이유를 남긴다.
SW_TEST_CASE( SocketEditModelTest, UnknownSocketIsRefused )
{
    CommandStack         modelStack{ kTestLimit };
    SocketEditModel      model{ modelStack };
    const expected<void> missing = model.setUnitTransform( hashed_string( "nothing" ), float4x4::Identity, float4x4::Identity );
    SW_REQUIRE_FALSE( missing.has_value() );
    SW_EXPECT_TRUE( missing.error().type() == Error::Type::NotFound );
    SW_EXPECT_FALSE( modelStack.canUndo() );
}

// 기즈모로 옮긴 소켓을 저장 글로 쓰고 다시 읽어도 같은 자리다.
SW_TEST_CASE( SocketEditModelTest, GizmoEditSurvivesSaveAndReload )
{
    const CharacterBoneArray bones = Util::makeBones();
    CommandStack             modelStack{ kTestLimit };
    SocketEditModel          model{ modelStack };
    Util::addGrip( model );
    const float4x4 target = float4x4::makeTrs( float3{ 0.25f, 1.5f, 0.1f }, quaternion::makeFromYawPitchRoll( float3{ 0.0f, 0.3f, 0.0f } ), float3{ 1.0f } );
    SW_REQUIRE_TRUE( model.setUnitTransform( hashed_string( "grip" ), target, bones._listModel[1] ).has_value() );
    CommandStack    reloadedStack{ kTestLimit };
    SocketEditModel reloaded{ reloadedStack };
    SW_REQUIRE_TRUE( SocketEditModelTestAccess::loadFromDetachedText( reloaded, SocketEditModelTestAccess::saveToString( model ), "test" ) );
    const SocketDef* pGrip = reloaded.findSocket( hashed_string( "grip" ) );
    SW_REQUIRE_NOT_NULL( pGrip );
    float4x4 unit{};
    SW_REQUIRE_TRUE( reloaded.getSockets().tryComputeSocketTransform( *pGrip, bones, unit ) );
    SW_EXPECT_TRUE( test::MatrixTestCompare::isNear( unit, target, 1.0e-3f ) ); // 회전은 파일에 도 단위 글로 적혀 소수 자리만큼 어긋난다
}

// 표를 풀어 둔 쪽이 세대로 다시 풀지 말지 정한다 — 표를 바꾸는 모든 길(편집 · 되돌리기 · 다시 하기 · 비우기)이 세대를 올리고, 읽기만 하면 올리지 않는다.
SW_TEST_CASE( SocketEditModelTest, RevisionRisesOnEveryTableChange )
{
    CommandStack    modelStack{ kTestLimit };
    SocketEditModel model{ modelStack };
    uint32          seen = model.getRevision();
    Util::addGrip( model );
    SW_EXPECT_TRUE( model.getRevision() != seen );
    seen = model.getRevision();
    (void)model.findSocket( hashed_string( "grip" ) );
    (void)SocketEditModelTestAccess::saveToString( model );
    SW_EXPECT_EQUAL( seen, model.getRevision() );
    SW_REQUIRE_TRUE( model.setTranslation( hashed_string( "grip" ), float3{ 1.0f, 0.0f, 0.0f } ).has_value() );
    SW_EXPECT_TRUE( model.getRevision() != seen );
    seen = model.getRevision();
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_TRUE( model.getRevision() != seen );
    seen = model.getRevision();
    SW_REQUIRE_TRUE( modelStack.redo() );
    SW_EXPECT_TRUE( model.getRevision() != seen );
    seen = model.getRevision();
    SW_REQUIRE_TRUE( model.removeSocket( hashed_string( "grip" ) ).has_value() );
    SW_EXPECT_TRUE( model.getRevision() != seen );
    seen = model.getRevision();
    model.clear();
    SW_EXPECT_TRUE( model.getRevision() != seen );
}

// 검사 결과는 표 세대 · 본 목록이 바뀔 때만 다시 낸다 — 프레임마다 부르는 소켓 탭이 같은 결과를 받고, 바뀌면 바로 따라온다.
SW_TEST_CASE( SocketEditModelTest, IssuesFollowTheTableAndTheBoneList )
{
    CommandStack    modelStack{ kTestLimit };
    SocketEditModel model{ modelStack };
    model.setBoneNames( { hashed_string( "root" ), hashed_string( "hand" ) } );
    Util::addGrip( model );
    SW_EXPECT_TRUE( model.pollIssues().empty() );
    model.setBoneNames( { hashed_string( "root" ) } ); // hand 가 없는 스켈레톤
    SW_EXPECT_EQUAL( size_t{ 1 }, model.pollIssues().size() );
    SW_EXPECT_EQUAL( size_t{ 1 }, model.pollIssues().size() ); // 바뀐 것이 없으면 같은 결과
    SW_REQUIRE_TRUE( modelStack.undo() );                       // 소켓이 사라졌다
    SW_EXPECT_TRUE( model.pollIssues().empty() );
    SW_REQUIRE_TRUE( modelStack.redo() );
    SW_EXPECT_EQUAL( size_t{ 1 }, model.pollIssues().size() );
}

SW_TEST_FILE_END()
