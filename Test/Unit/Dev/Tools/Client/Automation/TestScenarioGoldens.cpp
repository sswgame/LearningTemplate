#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationRunnerParams.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationGoldenUtil.h"

#include "Unit/Dev/Tools/Client/Automation/ScenarioFileCheck.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/System/Config/RHIBackend.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"

#include "sw/config/CookContract.gen.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestScenarioGoldens )

using namespace sw;

namespace
{
    struct ScenarioGoldensTestUtil
    {
        /** @brief Windows 검증 체인의 백엔드 꼬리(쿠킹 표 `scenario_backends`) — 저장소의 골든은 어느 호스트에서 보든 같으므로 호스트 플랫폼이 아니라 이 표와 대조한다. */
        static vector<string> getWindowsChainTags()
        {
            vector<string> listTag;
#define SW_GOLDEN_CHAIN_ROW( Backend ) listTag.emplace_back( *AutomationGoldenUtil::findBackendTag( static_cast<uint32>( RHIBackend::Backend ) ) );
            SW_RHI_SCENARIO_BACKENDS_Windows( SW_GOLDEN_CHAIN_ROW )
#undef SW_GOLDEN_CHAIN_ROW
                return listTag;
        }

        /**
         * @brief 한 폴더의 시나리오마다 `<ExpectImage>` 골든이 검증 체인 백엔드마다 있는지 봅니다. 시나리오가 없는 폴더면 false 입니다.
         * @details 백엔드를 고르는 시나리오(`<SkipUnless>` 는 능력이 없는 백엔드를 건너뛰고, `<SwapBackend>` 는 단언하는 때의 백엔드를 바꾼다)는 하나 이상이면 된다.
         */
        static bool validateFolder( string_view folder, const vector<string>& listTag )
        {
            vector<AssetID> listScenario;
            if ( AssetIO::collectAssets( AssetID{ folder }, ".scenario.xml", listScenario ) != AssetFolderListing::Listed )
                return false;
            for ( const AssetID& scenarioID : listScenario )
            {
                string text;
                SW_EXPECT_TRUE( AssetIO::readTextAsset( scenarioID, text ) );
                AutomationScenario scenario;
                if ( scenario.parse( text, string( scenarioID.view() ) ).has_value() == false )
                    continue; // 읽기 오류는 ScenarioFilesTest 가 낸다
                bool bChoosesBackend = false;
                for ( const AutomationStep& step : scenario.getSteps() )
                {
                    const string_view kind = step._kind;
                    bChoosesBackend        = bChoosesBackend || kind == "SkipUnless" || kind == "SwapBackend";
                }
                const string goldenFolder = AutomationGoldenUtil::makeGoldenFolderID( scenarioID.view() );
                for ( const AutomationStep& step : scenario.getSteps() )
                {
                    if ( string_view{ step._kind } != "ExpectImage" )
                        continue;
                    const expected<AutomationExpectImageParams> image = step.readPart<AutomationExpectImageParams>();
                    if ( image.has_value() == false )
                        continue; // 틀린 인자는 ScenarioFilesTest 가 낸다
                    StringBuilder<constant::buffer::kMax256> message;
                    message.appendFormat( "%# golden '%#' has no golden for:", scenarioID.view(), image->_golden );
                    uint32 foundCount   = 0;
                    uint32 missingCount = 0;
                    for ( const string& tag : listTag )
                    {
                        const string goldenID = AutomationGoldenUtil::makeGoldenID( goldenFolder, scenario.getName(), image->_golden, tag, "" );
                        if ( AssetIO::hasAsset( AssetID{ goldenID } ) )
                        {
                            ++foundCount;
                        }
                        else
                        {
                            message.appendFormat( " %#", tag );
                            ++missingCount;
                        }
                    }
                    const bool bCovered = bChoosesBackend ? foundCount > 0 : missingCount == 0;
                    SW_EXPECT_TRUE_MSG( bCovered, message.c_str() );
                }
            }
            return listScenario.empty() == false;
        }
    };
    using Util = ScenarioGoldensTestUtil;
} // namespace

// 검증 체인이 도는 백엔드마다 골든이 있어야 한다 — 체인에 백엔드를 더하면(WebGPU) 그 골든을 갖추기 전까지 여기서 진다. 쿠킹 표가 집합의 한 곳이다.
SW_TEST_CASE( ScenarioGoldensTest, EveryChainBackendHasGoldens )
{
    const vector<string> listTag = Util::getWindowsChainTags();
    SW_REQUIRE_FALSE( listTag.empty() );
    // 골든은 소스 트리의 픽스처 도메인에 있다 — 시나리오 세션처럼 붙이고, 이 케이스가 붙였으면 끝에 뗀다.
    AssetPaths&       paths         = engine::getSubsystem<AssetPaths>();
    const string_view fixtureDomain = AssetPaths::getDomainName( AssetDomainRole::ScenarioFixture );
    const bool        bWasMounted   = paths.isMountedDiskDomainID( fixtureDomain );
    SW_REQUIRE_TRUE( AutomationGoldenUtil::mountFixtureDomain() );
    SW_EXPECT_TRUE( Util::validateFolder( "dev/automation/engine", listTag ) );
    (void)Util::validateFolder( "dev/automation/engine/editor", listTag );
    (void)Util::validateFolder( "dev/automation/engine/rhi_swap", listTag );
    (void)Util::validateFolder( "dev/automation/engine/render", listTag );
    bool bGameScenario = false; // 묶음마다 시나리오가 있지는 않지만 게임 전체로는 하나 이상 있어야 한다
    for ( const string& gameFolder : test::listGameAutomationFolders( engine::getSubsystem<AssetPaths>().getRootFolderPath(), {} ) )
    {
        bGameScenario = Util::validateFolder( gameFolder, listTag ) || bGameScenario;
        for ( const string_view subFolder : { "desktop", "sequence", "showcase" } )
        {
            bGameScenario = Util::validateFolder( PathText::joinPath( gameFolder, subFolder ), listTag ) || bGameScenario;
        }
    }
    SW_EXPECT_TRUE( bGameScenario );
    if ( bWasMounted == false )
        SW_EXPECT_TRUE( paths.unmountDiskDomain( fixtureDomain ) );
}

// 골든 꼬리는 쿠킹 표의 명령줄 이름이다 — 판정기에 따로 적은 표가 WebGPU 를 빠뜨려 그 백엔드의 골든을 뜰 수 없었다.
SW_TEST_CASE( ScenarioGoldensTest, BackendTagsFollowTheCookTable )
{
    const optional<string_view> dx12 = AutomationGoldenUtil::findBackendTag( static_cast<uint32>( RHIBackend::DirectX12 ) );
    const optional<string_view> wgpu = AutomationGoldenUtil::findBackendTag( static_cast<uint32>( RHIBackend::WebGPU ) );
    SW_REQUIRE_TRUE( dx12.has_value() && wgpu.has_value() );
    SW_EXPECT_TRUE( *dx12 == "dx12" );
    SW_EXPECT_TRUE( *wgpu == "wgpu" );
    SW_EXPECT_FALSE( AutomationGoldenUtil::findBackendTag( static_cast<uint32>( RHIBackend::WebGPU ) + 1u ).has_value() );
}

SW_TEST_FILE_END()
