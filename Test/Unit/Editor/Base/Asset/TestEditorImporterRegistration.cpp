// EditorImporterRegistrationTest — 임포터 등록 줄이 부르는 쪽(명령줄 · 핫 리로드 · 인스펙터)의 전제를 지키는지: 명령줄이 부르는 id 가 있고, 잇는 임포터의 앞이 등록돼 있고, 원본 폴더가 겹치지 않고, 규칙 해석이 제 형식의 값을 낸다.
#include "pch.h"

#include "Editor/Base/Asset/EditorImporterRegistration.h"
#include "Editor/Base/Asset/ModelImport/ModelImportConfig.h"
#include "Editor/Base/Asset/Texture/TextureImportConfig.h"

#include "Engine/Data/Serialization/Reference/AssetMeta.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorImporterRegistration )

using namespace sw;
using namespace sw::editor;

namespace
{
    using ImporterList = NamedEntryRegistry<EditorImporterRegistration>;
} // namespace

/** @brief [EditorImporterRegistrationTest] 명령줄 표가 부르는 id 는 모두 등록돼 있고, 제 id 로 부르는 임포터다(다른 임포터에 잇지 않는다) */
SW_TEST_CASE( EditorImporterRegistrationTest, CommandLineImportersAreRegistered )
{
    for ( const string_view importerID : { string_view{ "Texture" }, string_view{ "TextureVariant" }, string_view{ "Model" }, string_view{ "Heightfield" }, string_view{ "SourceCompression" } } )
    {
        const EditorImporterRegistration* const pImporter = ImporterList::find( importerID );
        SW_REQUIRE_NOT_NULL( pImporter );
        SW_EXPECT_TRUE( pImporter->_pRunAfterID == nullptr );
    }
}

/** @brief [EditorImporterRegistrationTest] 잇는 임포터의 앞은 등록된 임포터이고 그 앞이 또 잇지 않는다(실행은 한 단계만 잇는다). 원본 폴더로 찾으면 제 줄이 나오고 바뀐 원본을 받는 함수가 있다 */
SW_TEST_CASE( EditorImporterRegistrationTest, RowsAreReachable )
{
    const uint32 importerCount = ImporterList::getCount();
    SW_REQUIRE_TRUE( importerCount > 0 );
    for ( uint32 index = 0; index < importerCount; ++index )
    {
        const EditorImporterRegistration& importer = ImporterList::getAt( index );
        SW_EXPECT_TRUE_MSG( importer._pfnImportAll != nullptr, importer._pID );
        if ( importer._pRunAfterID != nullptr )
        {
            const EditorImporterRegistration* const pPrevious = ImporterList::find( importer._pRunAfterID );
            SW_EXPECT_TRUE_MSG( pPrevious != nullptr && pPrevious->_pRunAfterID == nullptr, importer._pID );
        }
        if ( importer._sourceFolder.empty() )
            continue;
        SW_EXPECT_TRUE_MSG( EditorImporterRegistration::findBySourceFolder( importer._sourceFolder ) == &importer, importer._pID );
        SW_EXPECT_TRUE_MSG( importer._pfnImportChanged != nullptr, importer._pID );
    }
    SW_EXPECT_TRUE( EditorImporterRegistration::findBySourceFolder( "" ) == nullptr );
    SW_EXPECT_TRUE( EditorImporterRegistration::findBySourceFolder( "no_such_folder" ) == nullptr );
}

/** @brief [EditorImporterRegistrationTest] 인스펙터가 읽는 규칙 해석은 그 임포터의 규칙 형식 값을 낸다. 머티리얼 슬롯은 모델만 낸다 */
SW_TEST_CASE( EditorImporterRegistrationTest, ResolvedRulesCarryTheirType )
{
    const EditorImporterRegistration* const pModel   = ImporterList::find( "Model" );
    const EditorImporterRegistration* const pTexture = ImporterList::find( "Texture" );
    SW_REQUIRE_NOT_NULL( pModel );
    SW_REQUIRE_NOT_NULL( pTexture );
    SW_REQUIRE_TRUE( pModel->_pfnResolveRule != nullptr && pTexture->_pfnResolveRule != nullptr );
    SW_EXPECT_TRUE( pModel->_pfnResolveRule( "raw/common/models/rock.glb", {} )._rule.find<ModelImportRule>() != nullptr );
    SW_EXPECT_TRUE( pTexture->_pfnResolveRule( "raw/common/textures/rock.png", {} )._rule.find<TextureImportRule>() != nullptr );
    SW_EXPECT_TRUE( pModel->_pfnCollectMaterialSlots != nullptr && pModel->_pfnExtractMaterials != nullptr );
    SW_EXPECT_TRUE( pTexture->_pfnCollectMaterialSlots == nullptr && pTexture->_pfnExtractMaterials == nullptr );
}

SW_TEST_FILE_END()
