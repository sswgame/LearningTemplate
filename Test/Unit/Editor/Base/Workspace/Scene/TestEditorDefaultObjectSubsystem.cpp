// EditorDefaultObjectSubsystemTest — 기본값 비교용 객체(타입 기본 인스턴스 · 프리팹 원형)는 컴포넌트 훅 없이 매니저 하나에 살고, 값은 생성자 · 프리팹이 정한 것이다(nogpu).
// 결함: 인스펙터가 새 대상을 고른 UI 프레임이 원형마다 매니저를 세우고 훅(에셋 읽기 · 배치 짓기)을 돌리고 상태 XML 을 다시 파싱했다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Scene/EditorDefaultObjectSubsystem.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Asset/EditorScratchDomain.h"

SW_TEST_FILE_BEGIN( TestEditorDefaultObjectSubsystem )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct EditorDefaultObjectSubsystemTestInternal
    {
        /** @brief 루트 위치의 x 가 @p positionX 인 프리팹을 @p fileName 에 쓰고 캐시를 다시 읽힙니다. 에셋 id 를 돌려줍니다. */
        static string writePrefab( const test::EditorScratchDomain& domain, string_view fileName, int32 positionX )
        {
            StringBuilder<constant::buffer::kMax1024> builder;
            builder.appendFormat( "<Prefab formatVersion=\"0\" name=\"Crate\"><GameObject _schemaVersion=\"0\" _name=\"Crate\" _bActive=\"true\"><_listComponent>"
                                  "<SceneComponent _componentName=\"Root\" _localID=\"1\" _bActive=\"true\" _localPosition=\"%#,0,0\" /></_listComponent></GameObject></Prefab>",
                                  positionX );
            SW_EXPECT_TRUE( FileUtil::writeFile( domain.makeDiskPath( fileName ), builder.view() ).has_value() );
            const string id = test::EditorScratchDomain::makeID( fileName );
            SW_EXPECT_TRUE( EditorSubsystem::getSubsystem<AssetManager>().getAssetCache<PrefabCache>().reload( AssetID{ id } ) != ReloadResult::Failed );
            return id;
        }

        static const SceneComponent* findRootComponent( const GameObject* pRoot ) { return pRoot != nullptr ? pRoot->getComponent<SceneComponent>() : nullptr; }
    };
    using Util = EditorDefaultObjectSubsystemTestInternal;
} // namespace

/** @brief [EditorDefaultObjectSubsystemTest] 타입 기본 인스턴스는 훅을 부르지 않고(등록되지 않는다) 두 번째부터 같은 것을 준다 */
SW_TEST_CASE( EditorDefaultObjectSubsystemTest, TypeDefaultIsNotRegistered )
{
    EditorDefaultObjectSubsystem defaults;
    const Component* const       pDefault = defaults.getOrCreateDefault( *SceneComponent::StaticType() );
    SW_REQUIRE_NOT_NULL( pDefault );
    SW_EXPECT_FALSE( pDefault->isRegistered() );
    SW_EXPECT_TRUE( defaults.getOrCreateDefault( *SceneComponent::StaticType() ) == pDefault );
}

/** @brief [EditorDefaultObjectSubsystemTest] 프리팹 원형은 프리팹 값을 들고 훅을 부르지 않으며, 타입 기본 인스턴스와 매니저 하나를 함께 쓴다 */
SW_TEST_CASE( EditorDefaultObjectSubsystemTest, PrefabDefaultsShareOneManagerWithoutCallbacks )
{
    const test::EditorScratchDomain domain;
    const string                    firstID  = Util::writePrefab( domain, "default_first.prefab.xml", 3 );
    const string                    secondID = Util::writePrefab( domain, "default_second.prefab.xml", 5 );

    EditorDefaultObjectSubsystem defaults;
    const Component* const       pTypeDefault = defaults.getOrCreateDefault( *SceneComponent::StaticType() );
    SW_REQUIRE_NOT_NULL( pTypeDefault );
    const SceneComponent* const pFirst  = Util::findRootComponent( defaults.loadPrefabDefaultObject( firstID ) );
    const SceneComponent* const pSecond = Util::findRootComponent( defaults.loadPrefabDefaultObject( secondID ) );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_NOT_NULL( pSecond );
    SW_EXPECT_NEAR( 3.0f, pFirst->getLocalPosition()._x, 0.001f );
    SW_EXPECT_NEAR( 5.0f, pSecond->getLocalPosition()._x, 0.001f );
    SW_EXPECT_FALSE( pFirst->isRegistered() );
    SW_EXPECT_FALSE( pSecond->isRegistered() );
    SW_EXPECT_TRUE( pFirst->getOwner().getManager() == pTypeDefault->getOwner().getManager() );
    SW_EXPECT_TRUE( pSecond->getOwner().getManager() == pTypeDefault->getOwner().getManager() );
}

/** @brief [EditorDefaultObjectSubsystemTest] 프리팹을 다시 읽거나 한도를 넘어 원형을 내려도 함께 쓰는 매니저의 다른 기본값은 남고, 내린 원형은 매니저에 쌓이지 않는다 */
SW_TEST_CASE( EditorDefaultObjectSubsystemTest, ReplacedPrefabDefaultsLeaveTheManager )
{
    static constexpr int32          kPrefabCount = 20; // 원형 한도(16)보다 많다
    const test::EditorScratchDomain domain;
    EditorDefaultObjectSubsystem    defaults;
    const Component* const          pTypeDefault = defaults.getOrCreateDefault( *SceneComponent::StaticType() );
    SW_REQUIRE_NOT_NULL( pTypeDefault );

    const string reloadedID = Util::writePrefab( domain, "default_reloaded.prefab.xml", 1 );
    SW_REQUIRE_NOT_NULL( defaults.loadPrefabDefaultObject( reloadedID ) );
    const uint64 oldRootID = defaults.loadPrefabDefaultObject( reloadedID )->getObjectID();
    (void)Util::writePrefab( domain, "default_reloaded.prefab.xml", 2 );
    const SceneComponent* const pReloaded = Util::findRootComponent( defaults.loadPrefabDefaultObject( reloadedID ) );
    SW_REQUIRE_NOT_NULL( pReloaded );
    SW_EXPECT_NEAR( 2.0f, pReloaded->getLocalPosition()._x, 0.001f );
    const GameObjectManager* const pManager = pTypeDefault->getOwner().getManager();
    SW_REQUIRE_NOT_NULL( pManager );
    SW_EXPECT_NULL( pManager->findGameObjectByID( oldRootID ) );

    const uint64 evictedRootID = pReloaded->getOwner().getObjectID();
    for ( int32 index = 0; index < kPrefabCount; ++index )
    {
        fixed_string<constant::buffer::kMax64> fileName;
        formatstring( fileName, "default_evict_%#.prefab.xml", index );
        const string                id    = Util::writePrefab( domain, fileName.view(), index );
        const SceneComponent* const pRoot = Util::findRootComponent( defaults.loadPrefabDefaultObject( id ) );
        SW_REQUIRE_NOT_NULL( pRoot );
        SW_EXPECT_NEAR( static_cast<float32>( index ), pRoot->getLocalPosition()._x, 0.001f );
    }
    SW_EXPECT_NULL( pManager->findGameObjectByID( evictedRootID ) );
    SW_EXPECT_TRUE( defaults.getOrCreateDefault( *SceneComponent::StaticType() ) == pTypeDefault );
}

SW_TEST_FILE_END()
