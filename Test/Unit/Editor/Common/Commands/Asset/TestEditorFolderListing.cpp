// EditorFolderListingTest — 콘텐츠 브라우저 목록: 파생 뿌리의 임포트 산출물은 같은 목록의 원본 아래 하위 에셋으로 묶인다(nogpu, 디스크 없음).
#include "pch.h"

#include "Editor/Common/Commands/Asset/EditorFolderListing.h"

#include "Engine/Serialization/Reference/AssetDatabase.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;
using namespace sw::editor;

namespace
{
    struct EditorFolderListingTestUtil
    {
        static AssetIdentityRules makeRules()
        {
            AssetIdentityRules rules;
            rules._listHeaderSuffix   = { ".xml", ".material" };
            rules._listPackDomain     = { "game", "dlc" };
            rules._listImportedFolder = {
                AssetImportedFolder{  "models", { ".glb" }, { ".mesh", ".material" },  true},
                AssetImportedFolder{"textures", { ".png" },               { ".dds" }, false},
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
        Util::makeEntry( "imported/x/models/crate.mesh" ),
        Util::makeEntry( "imported/x/models/crate/materials/wood.material" ),
        Util::makeEntry( "imported/x/models/barrel.mesh" ), // 원본(barrel.glb)이 이 목록에 없다
    };
    EditorFolderListing::attachImportedOutputs( Util::makeRules(), listEntry );

    SW_REQUIRE_EQUAL( size_t{ 5 }, listEntry.size() );
    SW_EXPECT_TRUE( Util::find( listEntry, "imported/x/models/barrel.mesh" ) == nullptr );
    const EditorFolderListingEntry* pSource = Util::find( listEntry, "raw/x/models/crate.glb" );
    SW_REQUIRE_TRUE( pSource != nullptr );
    SW_EXPECT_EQUAL( 2u, pSource->_subAssetCount );
    SW_EXPECT_TRUE( pSource->_ownerSourceID.empty() );
    const EditorFolderListingEntry* pMesh     = Util::find( listEntry, "imported/x/models/crate.mesh" );
    const EditorFolderListingEntry* pMaterial = Util::find( listEntry, "imported/x/models/crate/materials/wood.material" );
    SW_REQUIRE_TRUE( pMesh != nullptr && pMaterial != nullptr );
    SW_EXPECT_EQUAL( string{ "raw/x/models/crate.glb" }, pMesh->_ownerSourceID );
    SW_EXPECT_EQUAL( string{ "raw/x/models/crate.glb" }, pMaterial->_ownerSourceID );
    SW_EXPECT_EQUAL( 0u, Util::find( listEntry, "raw/x/models/notes.txt" )->_subAssetCount );
    SW_EXPECT_EQUAL( 0u, Util::find( listEntry, "raw/x/models/sub" )->_subAssetCount );
}

/**
 * @brief [EditorFolderListingTest] 원본 종류가 내지 않는 접미사의 파생 파일(텍스처 원본 곁의 `.mesh`)은 그 원본에 묶이지 않고 빠진다
 */
SW_TEST_CASE( EditorFolderListingTest, OutputsOfOtherKindsDoNotAttach )
{
    using Util                             = EditorFolderListingTestUtil;
    vector<EditorFolderListingEntry> listEntry = {
        Util::makeEntry( "raw/x/textures/brick.png" ),
        Util::makeEntry( "imported/x/textures/brick.dds" ),
        Util::makeEntry( "imported/x/textures/brick.mesh" ), // textures 줄에서 나오지 않는 접미사다
    };
    EditorFolderListing::attachImportedOutputs( Util::makeRules(), listEntry );

    SW_REQUIRE_EQUAL( size_t{ 2 }, listEntry.size() );
    SW_EXPECT_EQUAL( 1u, Util::find( listEntry, "raw/x/textures/brick.png" )->_subAssetCount );
    SW_EXPECT_EQUAL( string{ "raw/x/textures/brick.png" }, Util::find( listEntry, "imported/x/textures/brick.dds" )->_ownerSourceID );
}
