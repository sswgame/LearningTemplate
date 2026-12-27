// PhysicsAssetTest — 물리 에셋(`PhysicsAsset`) 저장: 부모(`_base`)를 가리키던 에셋은 부모와 다른 칸만 쓰고 다시 읽으면 같은 값이다(nogpu).
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Physics/Asset/PhysicsAsset.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestPhysicsAsset )

using namespace sw;

namespace
{
    struct PhysicsAssetTestUtil
    {
        /** @brief 셰이프 하나(기본 상자)를 가진 바디입니다. */
        static PhysicsAssetBodyDef makeBody( const utf8* pBone, float32 mass )
        {
            PhysicsAssetBodyDef body;
            body._bone = hashed_string( pBone );
            body._mass = mass;
            body._shapeList.emplace_back();
            return body;
        }
    };
} // namespace

/**
 * @brief [PhysicsAssetTest] 변형 저장 — 부모를 가리키던 에셋은 부모와 다른 칸만 쓰고(고치지 않은 바디 · 셰이프는 적지 않는다), 저장 → 다시 읽기가 같은 값이다
 */
SW_TEST_CASE( PhysicsAssetTest, ChildSavesOnlyItsDifference )
{
    const test::ScopedScratchDomain domain;
    PhysicsAsset                    base;
    base._bodyList.push_back( PhysicsAssetTestUtil::makeBody( "pelvis", 10.0f ) );
    base._bodyList.push_back( PhysicsAssetTestUtil::makeBody( "spine", 6.0f ) );
    const optional<AbsolutePath> basePath = AbsolutePath::tryMake( domain.makeDiskPath( "base.physics.xml" ).str() );
    SW_REQUIRE_TRUE( basePath.has_value() );
    SW_REQUIRE_TRUE( base.saveToFile( *basePath ) );
    const string baseID = test::ScopedScratchDomain::makeID( "base.physics.xml" ).str();

    PhysicsAsset                             child;
    StringBuilder<constant::buffer::kMax256> childXML;
    childXML.appendFormat( "<PhysicsAsset _base=\"%#\" />", baseID );
    SW_REQUIRE_TRUE( child.loadFromDetachedText( childXML.view(), "child.physics.xml" ) );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( child._bodyList.size() ) );
    SW_EXPECT_EQUAL( baseID, child._baseID );
    child._bodyList[1]._mass = 4.0f;

    const optional<AbsolutePath> childPath = AbsolutePath::tryMake( domain.makeDiskPath( "child.physics.xml" ).str() );
    SW_REQUIRE_TRUE( childPath.has_value() );
    SW_REQUIRE_TRUE( child.saveToFile( *childPath ) );
    string saved;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( *childPath, saved ).has_value() );
    SW_EXPECT_EQUAL( baseID, DataInheritance::findBasePath( saved ) ); // 부모가 정체성(GUID)을 받았으면 `_base` 는 `guid:` 참조로 적힌다
    SW_EXPECT_TRUE( saved.find( "pelvis" ) == string::npos );          // 고치지 않은 바디는 물려받는다

    const shared_ptr<const PhysicsAsset> pReloaded = SharedAssetCache<PhysicsAsset>::acquire( test::ScopedScratchDomain::makeID( "child.physics.xml" ).view() ).snapshot();
    SW_REQUIRE_TRUE( pReloaded != nullptr );
    const PhysicsAsset& reloaded = *pReloaded;
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( reloaded._bodyList.size() ) );
    SW_EXPECT_NEAR( 10.0f, reloaded._bodyList[0]._mass, 0.0f );
    SW_EXPECT_NEAR( 4.0f, reloaded._bodyList[1]._mass, 0.0f );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( reloaded._bodyList[1]._shapeList.size() ) );
    SW_EXPECT_EQUAL( baseID, reloaded._baseID );
}

SW_TEST_FILE_END()
