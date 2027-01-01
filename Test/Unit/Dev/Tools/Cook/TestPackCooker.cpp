#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Cook/Interface/PackConfig.h"
#include "Dev/Tools/Cook/PackCooker.h"
#include "Dev/Tools/Cook/PackPatchBuilder.h"
#include "Dev/Tools/Cook/ShaderCookRequest.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/Pack/PackPatchManifest.h"
#include "Engine/Data/Content/Pack/PackStreamWriter.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/System/Config/ConfigReader.h"
#include "Engine/Text/Localization/LocalizationBinaryTable.h"
#include "Engine/Text/Localization/LocalizationProject.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestPackCooker )

using namespace sw;

namespace
{
    /** @struct PackCookerTestAccess @brief `PackCooker` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PackCookerTestAccess
    {
        static constexpr const utf8* kMakePackFileName       = "makePackFileName";
        static constexpr const utf8* kRemoveStalePacks       = "removeStalePacks";
        static constexpr const utf8* kEstimateFixedPackBytes = "estimateFixedPackBytes";
        static constexpr const utf8* kMakeRecordID           = "makeRecordID";

        static string makePackFileName( string_view domain, string_view chunk = {}, uint32 number = 0 ) { return test::ReflectedMethod<string( string_view, string_view, uint32 )>::callStatic<PackCooker>( kMakePackFileName, domain, chunk, number ); }
        static bool   removeStalePacks( const AbsolutePath& packOutputDir, const vector<string>& listWrittenPath, PackSweepScope scope ) { return test::ReflectedMethod<bool( const AbsolutePath&, const vector<string>&, PackSweepScope )>::callStatic<PackCooker>( kRemoveStalePacks, packOutputDir, listWrittenPath, scope ); }
        static uint64 estimateFixedPackBytes() { return test::ReflectedMethod<uint64()>::callStatic<PackCooker>( kEstimateFixedPackBytes ); }
        static string makeRecordID( string_view target, string_view cookedDir, string_view packName ) { return test::ReflectedMethod<string( string_view, string_view, string_view )>::callStatic<PackCooker>( kMakeRecordID, target, cookedDir, packName ); }
    };
} // namespace

// PackCookerTest — 팩 쿠커가 무엇을 담을지: 도메인의 팩 파일 이름, 원본 파일의 제외(전역 폴더 · 패턴, 규칙의 최상위 · 재귀 폴더 · 마디 패턴,
// 셰이더 원본, 다른 백엔드의 셰이더 바이너리, 빌드 타깃이 빼는 종류), 스테이징 산출물의 제외. 파일을 읽지 않는다(nogpu).

namespace
{
    constexpr string_view kShaderFolder = "dx12";

    PackConfig makeConfig()
    {
        PackConfig config;
        config._bExcludeRawShaderSource = true;
        config._listGlobalExcludeFolder.push_back( "temp" );
        config._listGlobalExcludePattern.push_back( "*.psd" );

        PackExcludeRule& topRule = config._listRule.emplace_back();
        topRule._name            = "editor";
        topRule._listExcludeFolder.push_back( "editor" );
        topRule._bRecursive = SW_FALSE;

        PackExcludeRule& deepRule = config._listRule.emplace_back();
        deepRule._name            = "sources";
        deepRule._listExcludeFolder.push_back( "source" );
        deepRule._listExcludePattern.push_back( "docs/*.md" );
        deepRule._bRecursive = SW_TRUE;
        return config;
    }

    bool includes( const PackConfig& config, string_view relativePath, BuildTarget buildTarget = BuildTarget::Game )
    {
        return PackCooker::shouldIncludeFile( relativePath, PackItemSource::Source, config, kShaderFolder, buildTarget );
    }

    bool includesStaged( const PackConfig& config, string_view relativePath, BuildTarget buildTarget = BuildTarget::Game )
    {
        return PackCooker::shouldIncludeFile( relativePath, PackItemSource::Staged, config, kShaderFolder, buildTarget );
    }
} // namespace

/**
 * @brief [PackCookerTest] 팩 파일 이름은 정규화(소문자)한 도메인의 `/` 를 `_` 로 바꾸고 `.pack` 을 붙인다(끝 `/` 는 뗀다)
 */
SW_TEST_CASE( PackCookerTest, PackFileNameFlattensTheDomain )
{
    SW_EXPECT_EQUAL( string( "engine.pack" ), PackCookerTestAccess::makePackFileName( "engine" ) );
    SW_EXPECT_EQUAL( string( "game.pack" ), PackCookerTestAccess::makePackFileName( "game" ) );
    SW_EXPECT_EQUAL( string( "mods_lantern.pack" ), PackCookerTestAccess::makePackFileName( "Mods\\Lantern/" ) );
}

/**
 * @brief [PackCookerTest] 팩 쿠킹 기록 id 는 스테이징 폴더(`--cooked-dir`)마다 다르다 — 프리셋이 나눠 쓰는 기록 자리에서 다른 프리셋의 스테이징을 입력으로 적은 기록을 되살리지 않는다
 * @details 같은 폴더는 표기(구분자 · 대소문자)가 달라도 같은 id 다. 타깃 · 팩 이름도 id 를 가른다.
 */
SW_TEST_CASE( PackCookerTest, RecordIDSeparatesStagingFolders )
{
    const string release  = PackCookerTestAccess::makeRecordID( "Client-dx12", "D:/Repo/build/Ninja-Release/Cooked", "engine.pack" );
    const string shipping = PackCookerTestAccess::makeRecordID( "Client-dx12", "D:/Repo/build/Ninja-Shipping/Cooked", "engine.pack" );
    SW_EXPECT_NOT_EQUAL( release, shipping );
    SW_EXPECT_EQUAL( release, PackCookerTestAccess::makeRecordID( "Client-dx12", "D:\\Repo\\build\\Ninja-Release\\Cooked", "engine.pack" ) );
    SW_EXPECT_NOT_EQUAL( release, PackCookerTestAccess::makeRecordID( "Server-dx12", "D:/Repo/build/Ninja-Release/Cooked", "engine.pack" ) );
    SW_EXPECT_NOT_EQUAL( release, PackCookerTestAccess::makeRecordID( "Client-dx12", "D:/Repo/build/Ninja-Release/Cooked", "common.pack" ) );
    SW_EXPECT_TRUE( StringUtil::startsWith( release, "packs" ) );
    SW_EXPECT_TRUE( StringUtil::endsWith( release, "engine.pack" ) );
}

/**
 * @brief [PackCookerTest] 버린 셰이더 바이너리는 출처 묶음 하나의 에셋이 모두 닿았을 때만(빈 묶음은 늘) 필요한 것이다 — 닿지 않은 개발 파이프라인이 요청한 것은 경고가 아니다
 */
SW_TEST_CASE( PackCookerTest, DroppedShaderIsNeededOnlyWhenAnOriginIsReached )
{
    // 바이너리 표는 요청의 묶음을 같이 든다(`ShaderCookRequest::OriginAssets`). 같은 묶음을 두 바이너리가 들어도 판정은 바이너리마다 따로다.
    const auto makeGroup = []( vector<string> listAsset )
    { return sw::make_shared<const vector<string>>( std::move( listAsset ) ); };
    const ShaderCookRequest::OriginAssets pLitGroup    = makeGroup( { "engine/pipelines/forward.xml", "game/materials/hub/rock.material" } );
    const ShaderCookRequest::OriginAssets pEmptyGroup  = makeGroup( {} );
    const PackShaderBinaryMap             mapRequested = {
        {  "engine/shaders/bin/dx12/gtao_ps.dxil", { "engine/shaders/lighting/gtao.hlsl", { makeGroup( { "engine/pipelines/deferred/deferred_pipeline_gi.xml" } ) } }},
        {   "engine/shaders/bin/dx12/lit_ps.dxil",                                                                       { "engine/shaders/lit.hlsl", { pLitGroup } }},
        {   "engine/shaders/bin/dx12/lit_vs.dxil",                                                                       { "engine/shaders/lit.hlsl", { pLitGroup } }},
        {"engine/shaders/bin/dx12/sprite_ps.dxil",                                                                  { "engine/shaders/sprite.hlsl", { pEmptyGroup } }}
    };
    const unordered_set<string> uniqueIncluded = { "engine/pipelines/forward.xml" };
    SW_EXPECT_FALSE( PackCooker::isRequestedByReachedOrigin( mapRequested, uniqueIncluded, "engine/shaders/bin/dx12/gtao_ps.dxil" ) );    // 출처가 닿지 않았다
    SW_EXPECT_FALSE( PackCooker::isRequestedByReachedOrigin( mapRequested, uniqueIncluded, "engine/shaders/bin/dx12/lit_ps.dxil" ) );     // 머티리얼이 닿지 않았다
    SW_EXPECT_TRUE( PackCooker::isRequestedByReachedOrigin( mapRequested, uniqueIncluded, "engine/shaders/bin/dx12/sprite_ps.dxil" ) );   // 늘 필요하다
    SW_EXPECT_FALSE( PackCooker::isRequestedByReachedOrigin( mapRequested, uniqueIncluded, "engine/shaders/bin/dx12/unknown_ps.dxil" ) ); // 요청 밖
    const unordered_set<string> uniqueBoth = { "engine/pipelines/forward.xml", "game/materials/hub/rock.material" };
    SW_EXPECT_TRUE( PackCooker::isRequestedByReachedOrigin( mapRequested, uniqueBoth, "engine/shaders/bin/dx12/lit_ps.dxil" ) );

    // 스트리핑: 요청에 든 변형만, 출처 묶음이 하나도 다 닿지 않았을 때 뺀다. 요청 밖 바이너리는 원본 규칙에 맡긴다.
    // 음성 대조: `isStrippedShaderVariant` 가 요청 밖(unknown)까지 빼면 넷째 단언이, 닿은 출처를 보지 않으면 셋째 · 다섯째 단언이 진다.
    SW_EXPECT_TRUE( PackCooker::isStrippedShaderVariant( mapRequested, uniqueIncluded, "engine/shaders/bin/dx12/gtao_ps.dxil" ) );
    SW_EXPECT_TRUE( PackCooker::isStrippedShaderVariant( mapRequested, uniqueIncluded, "engine/shaders/bin/dx12/lit_ps.dxil" ) );
    SW_EXPECT_FALSE( PackCooker::isStrippedShaderVariant( mapRequested, uniqueIncluded, "engine/shaders/bin/dx12/sprite_ps.dxil" ) ); // 표 요청은 늘 싣는다
    SW_EXPECT_FALSE( PackCooker::isStrippedShaderVariant( mapRequested, uniqueIncluded, "engine/shaders/bin/dx12/unknown_ps.dxil" ) );
    SW_EXPECT_FALSE( PackCooker::isStrippedShaderVariant( mapRequested, uniqueBoth, "engine/shaders/bin/dx12/lit_ps.dxil" ) );
    // 같은 묶음을 든 다른 바이너리(lit_vs)도 같은 판정이다.
    SW_EXPECT_TRUE( PackCooker::isStrippedShaderVariant( mapRequested, uniqueIncluded, "engine/shaders/bin/dx12/lit_vs.dxil" ) );
    SW_EXPECT_FALSE( PackCooker::isStrippedShaderVariant( mapRequested, uniqueBoth, "engine/shaders/bin/dx12/lit_vs.dxil" ) );
}

/**
 * @brief [PackCookerTest] 본편 셰이더의 변형을 DLC 만 요청하면 닿은 출처에 에셋을 둔 DLC 의 팩이 싣고, 본편도 요청하면 본편 팩이 싣는다 — 본편 팩은 DLC 가 있든 없든 같다
 * @details 본편 팩이 싣는 변형을 DLC 가 함께 쓰는데 출시한 본편의 내용 목록에 없으면 그 DLC 의 빠진 변형이다(`-dlc-base`).
 *          음성 대조: 본편만의 닿음을 보지 않으면 `rock` 단언이, 닿지 않은 묶음(가을 DLC)의 도메인까지 세면 `ice` 단언이 진다.
 */
SW_TEST_CASE( PackCookerTest, DLCOnlyShaderVariantsGoToTheDLCPack )
{
    const auto makeGroup = []( vector<string> listAsset )
    { return sw::make_shared<const vector<string>>( std::move( listAsset ) ); };
    const ShaderCookRequest::OriginAssets pBaseGroup      = makeGroup( { "engine/pipelines/forward.xml", "game/materials/hub/rock.material" } );
    const ShaderCookRequest::OriginAssets pWinterGroup    = makeGroup( { "engine/pipelines/forward.xml", "dlc/winter/materials/ice.material" } );
    const ShaderCookRequest::OriginAssets pSummerGroup    = makeGroup( { "engine/pipelines/forward.xml", "dlc/summer/materials/sand.material" } );
    const ShaderCookRequest::OriginAssets pUnreachedGroup = makeGroup( { "engine/pipelines/forward.xml", "dlc/autumn/materials/leaf.material" } ); // 닿지 않는다
    const PackShaderBinaryMap             mapRequested    = {
        { "engine/shaders/bin/dx12/lit_ps_ice.dxil", { "engine/shaders/lit.hlsl", { pWinterGroup, pUnreachedGroup } }},
        {"engine/shaders/bin/dx12/lit_ps_rock.dxil",      { "engine/shaders/lit.hlsl", { pBaseGroup, pWinterGroup } }},
        {"engine/shaders/bin/dx12/lit_ps_both.dxil",    { "engine/shaders/lit.hlsl", { pSummerGroup, pWinterGroup } }}
    };
    const unordered_set<string> uniqueBase = { "engine/pipelines/forward.xml", "game/materials/hub/rock.material" };
    const unordered_set<string> uniqueAll  = { "engine/pipelines/forward.xml", "game/materials/hub/rock.material", "dlc/winter/materials/ice.material", "dlc/summer/materials/sand.material" };

    SW_EXPECT_TRUE( ( PackCooker::findShaderVariantDLCs( mapRequested, uniqueAll, uniqueBase, "engine/shaders/bin/dx12/lit_ps_ice.dxil" ) == vector<string>{ "dlc/winter" } ) );
    SW_EXPECT_TRUE( PackCooker::findShaderVariantDLCs( mapRequested, uniqueAll, uniqueBase, "engine/shaders/bin/dx12/lit_ps_rock.dxil" ).empty() ); // 본편도 요청한다 — 본편 팩의 몫
    SW_EXPECT_TRUE( ( PackCooker::findShaderVariantDLCs( mapRequested, uniqueAll, uniqueBase, "engine/shaders/bin/dx12/lit_ps_both.dxil" ) == vector<string>{ "dlc/summer", "dlc/winter" } ) );
    SW_EXPECT_TRUE( PackCooker::findShaderVariantDLCs( mapRequested, uniqueAll, uniqueBase, "engine/shaders/bin/dx12/unknown_ps.dxil" ).empty() ); // 요청 밖
    // DLC 가 없는 쿠킹은 두 닿음이 같다 — 어느 변형도 옮기지 않는다.
    SW_EXPECT_TRUE( PackCooker::findShaderVariantDLCs( mapRequested, uniqueBase, uniqueBase, "engine/shaders/bin/dx12/lit_ps_ice.dxil" ).empty() );

    const vector<PackContentEntry> listOlderRelease = {
        PackContentEntry{ "engine/shaders/bin/dx12/sprite_ps.dxil", 1 }
    };
    SW_EXPECT_TRUE( ( PackCooker::findMissingReleasedShaderVariants( mapRequested, uniqueAll, uniqueBase, "dlc/winter", listOlderRelease ) == vector<string>{ "engine/shaders/bin/dx12/lit_ps_rock.dxil" } ) );
    SW_EXPECT_TRUE( PackCooker::findMissingReleasedShaderVariants( mapRequested, uniqueAll, uniqueBase, "dlc/summer", listOlderRelease ).empty() ); // 여름 DLC 는 그 변형을 쓰지 않는다
    const vector<PackContentEntry> listRelease = {
        PackContentEntry{ "Engine/Shaders/Bin/DX12/lit_ps_rock.dxil", 1 }
    };
    SW_EXPECT_TRUE( PackCooker::findMissingReleasedShaderVariants( mapRequested, uniqueAll, uniqueBase, "dlc/winter", listRelease ).empty() );
}

/**
 * @brief [PackCookerTest] 임포트 산출물은 담기고, 콘텐츠 트리에 원본을 두는 팩 포함 폴더(`_bPackedSource`)는 원본 파일만 담기고 장부는 빠진다 - 폴더 이름은 정체성 규칙(`AssetIdentity.json`)의 것이다
 * @details 나머지 원본은 도메인의 `raw` 폴더에 있어 팩이 훑지 않는다.
 */
SW_TEST_CASE( PackCookerTest, ImportSourceFoldersAreExcludedByTheIdentityRules )
{
    const PackConfig config;
    for ( const AssetImportedFolder& imported : engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>().getIdentityRules()._listImportedFolder )
    {
        StringBuilder<constant::buffer::kMax128> path;
        if ( imported._bPackedSource )
        {
            path.appendFormat( "shooter3d/%#/rock%#", imported._folder, imported._listSourceExtension[0] );
            SW_EXPECT_TRUE( includes( config, path.view() ) );
            path.clear();
            path.appendFormat( "shooter3d/%#/import.stamp", imported._folder );
            SW_EXPECT_FALSE( includes( config, path.view() ) );
            continue; // 팩 포함 폴더에는 원본 확장자 파일만 담는다
        }
        path.clear();
        path.appendFormat( "shooter3d/%#/rock%#", imported._folder, imported._listOutputSuffix[0] );
        SW_EXPECT_TRUE( includes( config, path.view() ) );
    }
}

/**
 * @brief [PackCookerTest] 전역 제외 폴더는 어느 깊이든, 전역 패턴은 파일 이름에, 비재귀 규칙은 도메인 바로 아래 폴더만, 재귀 규칙은 어느 깊이든 뺀다
 */
SW_TEST_CASE( PackCookerTest, ExcludeRulesFollowDepthAndPatterns )
{
    const PackConfig config = makeConfig();
    SW_EXPECT_TRUE( includes( config, "textures/rock.dds" ) );
    SW_EXPECT_FALSE( includes( config, "levels/temp/autosave.txt" ) );
    SW_EXPECT_FALSE( includes( config, "art/Concept.PSD" ) ); // 대소문자 무시
    SW_EXPECT_FALSE( includes( config, "editor/icons.txt" ) );
    SW_EXPECT_TRUE( includes( config, "ui/editor/icons.txt" ) ); // 비재귀 규칙은 최상위만
    SW_EXPECT_FALSE( includes( config, "models/hero/source/hero.blend" ) );
    SW_EXPECT_FALSE( includes( config, "docs/readme.md" ) );
    SW_EXPECT_TRUE( includes( config, "docs/guide/readme.md" ) ); // 마디 `*` 는 폴더를 넘지 않는다
}

/**
 * @brief [PackCookerTest] 셰이더 원본(`.hlsl` · `.hlsli` · `shaders/shared/` 의 `.h`)은 설정이 빼라면 빼고, 셰이더 바이너리는 담을 백엔드 폴더 것만 담는다
 * @details 변이: 판정에 파일 이름만 넘기면 `.h` 의 폴더를 몰라 배포 팩에 선언 헤더가 담긴다.
 */
SW_TEST_CASE( PackCookerTest, ShaderSourcesAndOtherBackendsAreExcluded )
{
    PackConfig config = makeConfig();
    SW_EXPECT_FALSE( includes( config, "shaders/lit.hlsl" ) );
    SW_EXPECT_FALSE( includes( config, "shaders/common.HLSLI" ) );
    SW_EXPECT_FALSE( includes( config, "shaders/shared/binding/binding_slots.h" ) );
    SW_EXPECT_TRUE( includes( config, "docs/notes.h" ) ); // 확장자만으로는 셰이더가 아니다
    SW_EXPECT_TRUE( includes( config, "shaders/bin/dx12/lit.cso" ) );
    SW_EXPECT_FALSE( includes( config, "shaders/bin/vulkan/lit.spv" ) );
    SW_EXPECT_FALSE( includes( config, "shaders/bin/dx11/lit.cso" ) );

    config._bExcludeRawShaderSource = false;
    SW_EXPECT_TRUE( includes( config, "shaders/lit.hlsl" ) );
    SW_EXPECT_TRUE( includes( config, "shaders/shared/binding/binding_slots.h" ) );
}

/**
 * @brief [PackCookerTest] 빌드 타깃이 빼는 종류(전용 서버의 `Texture`)는 원본 · 스테이징 모두 빼고, 다른 타깃은 담는다
 * @details 타깃 이름은 작업 키 · 스테이징 폴더(`Client-dx12`)에 든다. 철자가 바뀌면 모든 팩을 다시 구우므로 여기서 고정한다.
 */
SW_TEST_CASE( PackCookerTest, BuildTargetExcludesItsAssetTypes )
{
    const PackConfig config = makeConfig();
    SW_EXPECT_FALSE( includes( config, "textures/rock.dds", BuildTarget::Server ) );
    SW_EXPECT_TRUE( includes( config, "textures/rock.dds", BuildTarget::Game ) );
    SW_EXPECT_TRUE( includes( config, "textures/rock.dds", BuildTarget::Client ) );
    SW_EXPECT_FALSE( includesStaged( config, "textures/rock.dds", BuildTarget::Server ) );
    SW_EXPECT_TRUE( includesStaged( config, "textures/rock.dds" ) );

    SW_EXPECT_EQUAL( string( "Game" ), string( BuildTargetInfo::getName( BuildTarget::Game ) ) );
    SW_EXPECT_EQUAL( string( "Client" ), string( BuildTargetInfo::getName( BuildTarget::Client ) ) );
    SW_EXPECT_EQUAL( string( "Server" ), string( BuildTargetInfo::getName( BuildTarget::Server ) ) );
}

/**
 * @brief [PackCookerTest] 스테이징 산출물은 설정의 제외를 보지 않고 다른 백엔드의 셰이더 바이너리만 뺀다
 */
SW_TEST_CASE( PackCookerTest, StagedFilesOnlyDropOtherBackendShaders )
{
    const PackConfig config = makeConfig();
    SW_EXPECT_TRUE( includesStaged( config, "scenes/main.scene" ) );
    SW_EXPECT_TRUE( includesStaged( config, "editor/temp/x.txt" ) );
    SW_EXPECT_TRUE( includesStaged( config, "shaders/bin/dx12/lit.cso" ) );
    SW_EXPECT_FALSE( includesStaged( config, "shaders/bin/opengl/lit.spv" ) );
}

/**
 * @brief [PackCookerTest] 도메인 팩 나누기는 결정적이고 한도 안이다 — 청크 규칙이 항목을 이름 붙은 팩으로 보내고, 청크마다 경로 해시 순으로 한도를 넘기 전에 다음 번호로 넘긴다
 * @details 입력 순서가 달라도 같은 몫이고, 모든 항목이 정확히 한 몫에 든다. 한도보다 큰 항목 하나는 그 항목만 든 몫이 된다. 기본 청크 0 번은 빈 도메인에도 있다.
 */
SW_TEST_CASE( PackCookerTest, SplitIsDeterministicAndBounded )
{
    PackSplitSettings split;
    split._maxPackBytes = uint64{ 64 } * 1024;
    PackChunkRule& rule = split._listChunkRule.emplace_back();
    rule._name          = "music";
    rule._listPattern.push_back( "audio/music/**" );

    vector<PackCooker::SplitEntry> listEntry;
    for ( uint32 index = 0; index < 40; ++index )
    {
        string path = "data/item";
        path.push_back( static_cast<utf8>( '0' + index / 10 ) );
        path.push_back( static_cast<utf8>( '0' + index % 10 ) );
        path += ".xml";
        listEntry.push_back( PackCooker::SplitEntry{ path, 3000 + uint64{ index } * 7 } ); // 섹터로 올리면 4 KiB 남짓 — 몫마다 열몇 개
    }
    listEntry.push_back( PackCooker::SplitEntry{ "audio/music/a.ogg", 40000 } );
    listEntry.push_back( PackCooker::SplitEntry{ "audio/music/b.ogg", 40000 } );
    listEntry.push_back( PackCooker::SplitEntry{ "textures/huge.dds", 200000 } );

    const expected<vector<PackCooker::Part>> listPart = PackCooker::splitIntoParts( listEntry, split, {} );
    SW_REQUIRE_TRUE( listPart.has_value() );
    vector<PackCooker::SplitEntry>           listReversed( listEntry.rbegin(), listEntry.rend() );
    const expected<vector<PackCooker::Part>> listReversedPart = PackCooker::splitIntoParts( listReversed, split, {} );
    SW_REQUIRE_TRUE( listReversedPart.has_value() );
    SW_REQUIRE_EQUAL( listPart->size(), listReversedPart->size() );
    for ( size_t index = 0; index < listPart->size(); ++index )
    {
        SW_EXPECT_TRUE( ( *listPart )[index]._chunk == ( *listReversedPart )[index]._chunk );
        SW_EXPECT_EQUAL( ( *listPart )[index]._number, ( *listReversedPart )[index]._number );
        SW_EXPECT_TRUE( ( *listPart )[index]._listPathHash == ( *listReversedPart )[index]._listPathHash );
    }

    SW_REQUIRE_TRUE( listPart->empty() == false );
    SW_EXPECT_TRUE( listPart->front().isFirstPack() );
    unordered_map<uint64, string> mapHashToChunk;
    uint32                        musicPartCount = 0;
    for ( const PackCooker::Part& part : *listPart )
    {
        SW_EXPECT_TRUE( part._packBytes + PackCookerTestAccess::estimateFixedPackBytes() <= split._maxPackBytes || part._listPathHash.size() == 1 ); // 한도 안이거나 큰 항목 하나
        musicPartCount += part._chunk == "music" ? 1u : 0u;
        for ( const uint64 pathHash : part._listPathHash )
        {
            SW_EXPECT_TRUE( mapHashToChunk.emplace( pathHash, part._chunk ).second ); // 한 몫에만
        }
    }
    SW_EXPECT_EQUAL( listEntry.size(), mapHashToChunk.size() );
    SW_EXPECT_EQUAL( 2u, musicPartCount );  // 둘을 합친 어림은 한도를 넘는다
    SW_EXPECT_TRUE( listPart->size() > 4 ); // 기본 청크도 여러 몫으로 나뉜다
    SW_EXPECT_TRUE( mapHashToChunk[PackStreamWriter::makePathHash( "audio/music/a.ogg" )] == "music" );
    SW_EXPECT_TRUE( mapHashToChunk[PackStreamWriter::makePathHash( "data/item07.xml" )].empty() );

    // 빈 도메인도 첫 팩이 있고, 파일 이름에 쓸 수 없는 청크 이름은 오류다.
    const expected<vector<PackCooker::Part>> listEmptyPart = PackCooker::splitIntoParts( vector<PackCooker::SplitEntry>{}, split, {} );
    SW_REQUIRE_TRUE( listEmptyPart.has_value() && listEmptyPart->size() == 1 );
    SW_EXPECT_TRUE( listEmptyPart->front().isFirstPack() );
    PackSplitSettings badName            = split;
    badName._listChunkRule.front()._name = "music.hd";
    SW_EXPECT_FALSE( PackCooker::splitIntoParts( listEntry, badName, {} ).has_value() );

    SW_EXPECT_EQUAL( string( "game.pack" ), PackCookerTestAccess::makePackFileName( "game" ) );
    SW_EXPECT_EQUAL( string( "game.2.pack" ), PackCookerTestAccess::makePackFileName( "game", "", 2 ) );
    SW_EXPECT_EQUAL( string( "game.music.0.pack" ), PackCookerTestAccess::makePackFileName( "game", "music", 0 ) );
}

/**
 * @brief [PackCookerTest] 저장소의 실제 팩 규칙(`Config/Engine/PackConfig.json`)은 저작 번역 XML(원문 `*.strings.xml` · 번역 `*.translation.xml`)을 팩 색인에 넣지 않는다 — 어느 빌드 타깃이든
 * @details 쿠킹본 구성은 프로젝트 파일과 `.locres` 만 읽는다(`MountedLocalizationProject::loadFromAsset`). 고르기와 팩 쓰기가 모두 이 판정(`shouldIncludeFile`)을 지난다(감사 A-16).
 */
SW_TEST_CASE( PackCookerTest, RealPackRulesExcludeLocalizationAuthoringTables )
{
    const expected<PackConfig> loadedConfig = ConfigReader::readConfig( PackConfig::kConfigFile );
    SW_REQUIRE_TRUE( loadedConfig.has_value() );
    const PackConfig&                       config = *loadedConfig;
    fixed_string<constant::buffer::kMax128> stringTable;
    formatstring( stringTable, "localization/engine%#", SourceStringTable::kExtension );
    fixed_string<constant::buffer::kMax128> translationTable;
    formatstring( translationTable, "localization/ko%#", TranslationTable::kExtension );
    fixed_string<constant::buffer::kMax128> project;
    formatstring( project, "localization/engine%#", LocalizationProject::kExtension );
    fixed_string<constant::buffer::kMax128> cookedTable;
    formatstring( cookedTable, "localization/engine.ko%#", LocalizationBinaryTable::kExtension );
    for ( const BuildTarget buildTarget : { BuildTarget::Game, BuildTarget::Client, BuildTarget::Server } )
    {
        fixed_string<constant::buffer::kMax64> label;
        formatstring( label, "build target %#", BuildTargetInfo::getName( buildTarget ) );
        SW_EXPECT_FALSE_MSG( includes( config, stringTable, buildTarget ), label );
        SW_EXPECT_FALSE_MSG( includes( config, translationTable, buildTarget ), label );
        SW_EXPECT_TRUE_MSG( includes( config, project, buildTarget ), label );
        SW_EXPECT_TRUE_MSG( includesStaged( config, cookedTable, buildTarget ), label );
    }
}

/**
 * @brief [PackCookerTest] 쿠킹 끝의 팩 폴더 정리는 이번에 쓰지 않은 팩을 어느 자리에서든 지우고 빈 폴더를 없앤다. 쓴 팩과 팩이 아닌 파일은 남긴다
 * @details 결함: 지난 쿠킹이 쓴 이름의 장부로 도메인 폴더 · `chunks/` 만 정리해, 배치를 바꾼 뒤 팩 폴더 바로 아래의 옛 팩 40 개(638 MB)와 빈 도메인 폴더가 남았다.
 *          자동화 전용 팩의 도메인(`dev`)처럼 이 쿠킹이 굽지 않는 도메인의 옛 팩이 남으면 기동이 그 폴더의 팩을 읽다 거절한다.
 */
SW_TEST_CASE( PackCookerTest, StalePacksAndEmptyFoldersAreRemoved )
{
    const AbsolutePath root       = test::TestRunner::makeScratchPath( "PackStale" );
    const AbsolutePath packFolder = root.join( "Packs" );
    const utf8* const  kArrFile[] = { "engine/engine.pack", "game/game.pack", "chunks/game.scene_a.0.pack", "Game/Game.1.Pack", "engine.pack", "game.scene_a.0.pack",
                                      "game/game.2.pack", "game/handmade.pack", "chunks/old.scene_old_a.0.pack", "dev/dev_engine.pack", "old/deep/old.pack", "cook.record",
                                      "patch_2.packpatch", "notes/readme.txt" };
    for ( const utf8* pName : kArrFile )
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( packFolder.join( pName ), "x" ).has_value() );
    }
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( packFolder.join( "empty" ) ).has_value() );
    SW_REQUIRE_TRUE( PackPatchBuilder::writeNoPatchingRecord( packFolder.join( PackBuildRecord::kFileName ) ) );

    // 쓴 경로는 쿠커의 철자(소문자)다 — 디스크의 철자가 달라도(대소문자를 가리지 않는 파일 시스템) 방금 쓴 팩을 지우지 않는다.
    const vector<string> listWrittenPath{ "engine/engine.pack", "game/game.pack", "chunks/game.scene_a.0.pack", "game/game.1.pack" };
    SW_REQUIRE_TRUE( PackCookerTestAccess::removeStalePacks( packFolder, listWrittenPath, PackSweepScope::WholeFolder ) );
    for ( const utf8* pKept : { "engine/engine.pack", "game/game.pack", "chunks/game.scene_a.0.pack", "Game/Game.1.Pack", "cook.record", "patch_2.packpatch", "notes/readme.txt" } )
    {
        SW_EXPECT_TRUE_MSG( FileUtil::exists( packFolder.join( pKept ) ), pKept );
    }
    SW_EXPECT_TRUE( FileUtil::exists( packFolder.join( PackBuildRecord::kFileName ) ) );
    for ( const utf8* pRemoved : { "engine.pack", "game.scene_a.0.pack", "game/game.2.pack", "game/handmade.pack", "chunks/old.scene_old_a.0.pack", "dev/dev_engine.pack", "old/deep/old.pack" } )
    {
        SW_EXPECT_FALSE_MSG( FileUtil::exists( packFolder.join( pRemoved ) ), pRemoved );
    }
    for ( const utf8* pEmptyFolder : { "dev", "old", "empty" } )
    {
        SW_EXPECT_FALSE_MSG( FileUtil::isFolder( packFolder.join( pEmptyFolder ) ), pEmptyFolder );
    }
    SW_EXPECT_TRUE( FileUtil::isFolder( packFolder.join( "chunks" ) ) && FileUtil::isFolder( packFolder.join( "notes" ) ) );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [PackCookerTest] 지난 쿠킹의 빌드 기록이 없는 폴더와 쓴 팩이 없는 쿠킹은 아무것도 지우지 않는다 — 잘못 준 `--pack-dir` 가 남의 `.pack` 을 지우지 않는다
 */
SW_TEST_CASE( PackCookerTest, PackFolderWithoutBuildRecordIsNotSwept )
{
    const AbsolutePath root       = test::TestRunner::makeScratchPath( "PackNotOwned" );
    const AbsolutePath packFolder = root.join( "Packs" );
    for ( const utf8* pName : { "engine/engine.pack", "other.pack", "other/a.pack" } )
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( packFolder.join( pName ), "x" ).has_value() );
    }
    vector<string> listWrittenPath;
    listWrittenPath.emplace_back( "engine/engine.pack" );
    SW_REQUIRE_TRUE( PackCookerTestAccess::removeStalePacks( packFolder, listWrittenPath, PackSweepScope::WholeFolder ) );
    SW_EXPECT_TRUE( FileUtil::exists( packFolder.join( "other.pack" ) ) && FileUtil::exists( packFolder.join( "other/a.pack" ) ) );

    SW_REQUIRE_TRUE( PackPatchBuilder::writeNoPatchingRecord( packFolder.join( PackBuildRecord::kFileName ) ) );
    SW_REQUIRE_TRUE( PackCookerTestAccess::removeStalePacks( packFolder, vector<string>{}, PackSweepScope::WholeFolder ) );
    SW_EXPECT_TRUE( FileUtil::exists( packFolder.join( "engine/engine.pack" ) ) && FileUtil::exists( packFolder.join( "other.pack" ) ) );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

/**
 * @brief [PackCookerTest] 일부 도메인만 쓰는 쿠킹(`-cook-dlc`)은 쓴 도메인의 옛 팩만 지우고 굽지 않은 도메인의 팩은 남긴다
 */
SW_TEST_CASE( PackCookerTest, PartialCookSweepsOnlyItsDomains )
{
    const AbsolutePath root       = test::TestRunner::makeScratchPath( "PackPartialSweep" );
    const AbsolutePath packFolder = root.join( "Packs" );
    for ( const utf8* pName : { "dlc/dlc_winter.pack", "dlc/dlc_winter.1.pack", "chunks/dlc_winter.scene_a.0.pack", "dlc/dlc_summer.pack", "game/game.pack", "game/game.1.pack" } )
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( packFolder.join( pName ), "x" ).has_value() );
    }
    SW_REQUIRE_TRUE( PackPatchBuilder::writeNoPatchingRecord( packFolder.join( PackBuildRecord::kFileName ) ) );
    vector<string> listWrittenPath;
    listWrittenPath.emplace_back( "dlc/dlc_winter.pack" );
    SW_REQUIRE_TRUE( PackCookerTestAccess::removeStalePacks( packFolder, listWrittenPath, PackSweepScope::WrittenDomains ) );
    SW_EXPECT_FALSE( FileUtil::exists( packFolder.join( "dlc/dlc_winter.1.pack" ) ) || FileUtil::exists( packFolder.join( "chunks/dlc_winter.scene_a.0.pack" ) ) );
    for ( const utf8* pKept : { "dlc/dlc_winter.pack", "dlc/dlc_summer.pack", "game/game.pack", "game/game.1.pack" } )
    {
        SW_EXPECT_TRUE_MSG( FileUtil::exists( packFolder.join( pKept ) ), pKept );
    }
    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

SW_TEST_FILE_END()
