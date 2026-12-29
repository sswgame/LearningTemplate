// EditorAssetImportPlanTest: 임포트 잡이 바뀐 원본을 임포터마다 한 묶음으로 나눈다(스탬프와 원본 사이 순서 의존이 폴더를 넘으므로 폴더로 쪼개지 않는다).
#include "pch.h"

#include "Editor/Base/Asset/AssetImportPipeline.h"
#include "Editor/Base/Workspace/Asset/EditorAssetImportJob.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorAssetImportPlan )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorAssetImportJobTestAccess @brief `EditorAssetImportJob` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorAssetImportJobTestAccess
    {
        static constexpr const utf8* kPlanBatches = "planBatches";

        static vector<vector<uint32>> planBatches( const vector<EditorAssetImportItem>& listItem ) { return test::ReflectedMethod<vector<vector<uint32>>( const vector<EditorAssetImportItem>& )>::callStatic<EditorAssetImportJob>( kPlanBatches, listItem ); }
    };

    struct EditorAssetImportPlanTestInternal
    {
        static void importA( AssetSourceBatch& /*batch*/ ) {}
        // 본문이 importA 와 달라야 한다 — 같으면 Release 링커가 두 함수를 하나로 접어(ICF) 주소가 같아지고, 계획이 "다른 임포터" 를 가르지 못한다.
        static void importB( AssetSourceBatch& batch ) { batch._listItem.clear(); }
    };
} // namespace

/**
 * @brief [EditorAssetImportPlanTest] 같은 임포터의 원본은 폴더가 달라도 한 묶음이고 입력 순서를 지키며, 다른 임포터는 같은 폴더라도 따로다
 */
SW_TEST_CASE( EditorAssetImportPlanTest, OneBatchPerImporter )
{
    using Internal = EditorAssetImportPlanTestInternal;
    const vector<EditorAssetImportItem> listItem{
        EditorAssetImportItem{  "raw/a/x.glb", &Internal::importA},
        EditorAssetImportItem{  "raw/a/t.png", &Internal::importB},
        EditorAssetImportItem{  "raw/b/y.glb", &Internal::importA},
        EditorAssetImportItem{"raw/a/x/z.glb", &Internal::importA},
    };
    const vector<vector<uint32>> listBatch = EditorAssetImportJobTestAccess::planBatches( listItem );
    SW_REQUIRE_TRUE( listBatch.size() == 2 );
    SW_EXPECT_TRUE( ( listBatch[0] == vector<uint32>{ 0, 2, 3 } ) );
    SW_EXPECT_TRUE( ( listBatch[1] == vector<uint32>{ 1 } ) );
    SW_EXPECT_TRUE( EditorAssetImportJobTestAccess::planBatches( {} ).empty() );
}

/**
 * @brief [EditorAssetImportPlanTest] 임포터가 없는 항목(원본이 아닌 바뀐 입력, 립싱크 분석 표 XML 같은)은 어느 묶음에도 들지 않는다
 * @details 잡은 그 항목으로 역참조만 찾아 그 입력을 적은 원본(음성)을 결과에 싣고, 핫 리로드가 그 원본의 임포터로 다음 잡에 올린다. 역참조는 `AssetImportDigestTest` 가 덮는다.
 */
SW_TEST_CASE( EditorAssetImportPlanTest, ChangedInputJoinsNoBatch )
{
    using Internal = EditorAssetImportPlanTestInternal;
    const vector<EditorAssetImportItem> listItem{
        EditorAssetImportItem{"engine/settings/lipsync.xml",            nullptr},
        EditorAssetImportItem{            "raw/voice/a.wav", &Internal::importA},
    };
    const vector<vector<uint32>> listBatch = EditorAssetImportJobTestAccess::planBatches( listItem );
    SW_REQUIRE_TRUE( listBatch.size() == 1 );
    SW_EXPECT_TRUE( ( listBatch[0] == vector<uint32>{ 1 } ) );
    SW_EXPECT_TRUE( EditorAssetImportJobTestAccess::planBatches( {
                                                                     EditorAssetImportItem{ "engine/settings/lipsync.xml", nullptr }
    } )
                        .empty() );
}

SW_TEST_FILE_END()
