// EditorFolderListingTest — 콘텐츠 브라우저 목록: 원본 폴더 목록에 붙인 콘텐츠의 임포트 산출물은 같은 목록의 원본 아래 하위 에셋으로 묶인다(nogpu). 목록 · 색인 · 종류 판정이 워커에서 도는지도 본다.
#include "pch.h"

#define SW_TEST_INTERNAL // 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"

#include "Editor/Base/Asset/EditorAssetIndex.h"
#include "Editor/Base/Commands/Asset/EditorFolderListing.h"
#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Editor/Base/Workspace/ScopedEditorScope.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorFolderListing )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorFolderListingTestAccess @brief `EditorFolderListing` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorFolderListingTestAccess
    {
        static constexpr const utf8* kAttachImportedOutputs = "attachImportedOutputs";

        static void attachImportedOutputs( const AssetIdentityRules& rules, vector<EditorFolderListingEntry>& inoutList ) { test::ReflectedMethod<void( const AssetIdentityRules&, vector<EditorFolderListingEntry>& )>::callStatic<EditorFolderListing>( kAttachImportedOutputs, rules, inoutList ); }
    };

    struct EditorFolderListingTestUtil
    {
        static AssetIdentityRules makeRules()
        {
            AssetIdentityRules rules;
            rules._listImportedFolder = {
                AssetImportedFolder{  "models", { ".glb" }, { ".mesh", ".material" },  true, false, { AssetFormatFolder{ ".material", "materials" } }},
                AssetImportedFolder{"textures", { ".png" },               { ".dds" }, false, false, {}},
            };
            return rules;
        }

        static EditorFolderListingEntry makeEntry( string_view assetID, bool bIsFolder = false )
        {
            EditorFolderListingEntry entry;
            entry._relativePath = string{ assetID };
            entry._name         = string{ assetID.substr( assetID.rfind( '/' ) + 1 ) };
            entry._bIsFolder    = bIsFolder;
            return entry;
        }

        static const EditorFolderListingEntry* find( const vector<EditorFolderListingEntry>& listEntry, string_view assetID )
        {
            for ( const EditorFolderListingEntry& entry : listEntry )
            {
                if ( entry._relativePath == assetID )
                    return &entry;
            }
            return nullptr;
        }
    };
} // namespace

/**
 * @brief [EditorFolderListingTest] 원본 폴더 목록 — 산출물(파일 · 원본 줄기 폴더 아래 파일)은 원본의 하위 에셋이 되고, 원본이 목록에 없는 산출물은 빠진다. 손 에셋 · 폴더는 그대로다
 */
SW_TEST_CASE( EditorFolderListingTest, ImportOutputsBecomeSubAssetsOfTheirSource )
{
    using Util                             = EditorFolderListingTestUtil;
    vector<EditorFolderListingEntry> listEntry = {
        Util::makeEntry( "raw/x/models/sub", true ),
        Util::makeEntry( "raw/x/models/crate.glb" ),
        Util::makeEntry( "raw/x/models/notes.txt" ),
        Util::makeEntry( "x/models/crate.mesh" ),
        Util::makeEntry( "x/materials/crate/wood.material" ),
        Util::makeEntry( "x/models/barrel.mesh" ), // 원본(barrel.glb)이 이 목록에 없다
    };
    EditorFolderListingTestAccess::attachImportedOutputs( Util::makeRules(), listEntry );

    SW_REQUIRE_EQUAL( size_t{ 5 }, listEntry.size() );
    SW_EXPECT_TRUE( Util::find( listEntry, "x/models/barrel.mesh" ) == nullptr );
    const EditorFolderListingEntry* pSource = Util::find( listEntry, "raw/x/models/crate.glb" );
    SW_REQUIRE_TRUE( pSource != nullptr );
    SW_EXPECT_EQUAL( 2u, pSource->_subAssetCount );
    SW_EXPECT_TRUE( pSource->_ownerSourceID.empty() );
    const EditorFolderListingEntry* pMesh     = Util::find( listEntry, "x/models/crate.mesh" );
    const EditorFolderListingEntry* pMaterial = Util::find( listEntry, "x/materials/crate/wood.material" );
    SW_REQUIRE_TRUE( pMesh != nullptr && pMaterial != nullptr );
    SW_EXPECT_EQUAL( string{ "raw/x/models/crate.glb" }, pMesh->_ownerSourceID );
    SW_EXPECT_EQUAL( string{ "raw/x/models/crate.glb" }, pMaterial->_ownerSourceID );
    SW_EXPECT_EQUAL( 0u, Util::find( listEntry, "raw/x/models/notes.txt" )->_subAssetCount );
    SW_EXPECT_EQUAL( 0u, Util::find( listEntry, "raw/x/models/sub" )->_subAssetCount );
}

/**
 * @brief [EditorFolderListingTest] 원본 종류가 내지 않는 접미사의 콘텐츠 파일(텍스처 원본 곁의 `.mesh`)은 그 원본에 묶이지 않고 빠진다
 */
SW_TEST_CASE( EditorFolderListingTest, OutputsOfOtherTypesDoNotAttach )
{
    using Util                             = EditorFolderListingTestUtil;
    vector<EditorFolderListingEntry> listEntry = {
        Util::makeEntry( "raw/x/textures/brick.png" ),
        Util::makeEntry( "x/textures/brick.dds" ),
        Util::makeEntry( "x/textures/brick.mesh" ), // textures 줄에서 나오지 않는 접미사다
    };
    EditorFolderListingTestAccess::attachImportedOutputs( Util::makeRules(), listEntry );

    SW_REQUIRE_EQUAL( size_t{ 2 }, listEntry.size() );
    SW_EXPECT_EQUAL( 1u, Util::find( listEntry, "raw/x/textures/brick.png" )->_subAssetCount );
    SW_EXPECT_EQUAL( string{ "raw/x/textures/brick.png" }, Util::find( listEntry, "x/textures/brick.dds" )->_ownerSourceID );
}

/**
 * @brief [EditorFolderListingTest] 에디터 범위가 떠 있는 동안 색인 스캔 · 원본 폴더 목록 · 종류 판정을 다른 스레드에서 돌려도 에디터 범위를 찾지 않는다
 * @details 셋 다 에디터가 워커에 넘기는 일이고 기동 설정(에셋 정체성 규칙 · 참조 도메인)을 읽는다. 에디터 범위는 등록한 스레드만 찾을 수 있어(`assertEditorThread`) 거기서 찾으면 에디터가 첫 스캔에서 멈춘다.
 */
SW_TEST_CASE( EditorFolderListingTest, WorkersDoNotLookUpTheEditorScope )
{
    const AbsolutePath root = sw::test::TestRunner::makeScratchPath( "worker" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( AssetPaths::joinContentPath( root, "game/a/scene.scene.xml" ), "<Scene>\n  <Sprite _texture=\"game/a/now.png\"/>\n</Scene>\n" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( AssetPaths::joinContentPath( root, "game/a/now.png" ), "png" ).has_value() );
    const AssetPaths&  assetPaths   = engine::EngineScopeUtil::getSubsystem<AssetPaths>();
    const AbsolutePath sourceFolder = AssetPaths::joinContentPath( assetPaths.getRootFolderPath(), "raw/common/heightfields" ); // 원본 폴더라야 산출물 규칙까지 지난다

    SubsystemCollection                 scope;
    const ScopedEditorScope             scopedEditor( scope );
    const sw::test::ScopedAssertCapture capture;
    EditorAssetIndexData                data{};
    vector<EditorFolderListingEntry>    listEntry;
    bool                                bKnownType = false;
    thread                              worker( ThreadTestAccess::getKey(), "TestWorker", [&root, &assetPaths, &sourceFolder, &data, &listEntry, &bKnownType]()
    {
        EditorAssetIndex::scan( root, {}, data, nullptr );
        EditorFolderListing::collectFolderListing( assetPaths, sourceFolder, listEntry, ScanDepth::TopOnly );
        bKnownType = EditorAssetTypeRegistry::findType( "raw/common/textures/rock.png" ).isUnknown() == false;
    } );
    worker.join();
    SW_EXPECT_EQUAL( 0u, capture.getCount() );
    SW_EXPECT_FALSE( listEntry.empty() );
    SW_EXPECT_TRUE( bKnownType );
    EditorAssetIndex index;
    index.assign( std::move( data ) );
    SW_EXPECT_EQUAL( 1u, index.countReferrerFiles( "game/a/now.png" ) );
}

SW_TEST_FILE_END()
