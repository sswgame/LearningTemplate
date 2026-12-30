// 셰이더 요청 기록(`ShaderRequestLog`) — 실행이 쓴 요청을 형식별로 중복 없이 모으고, 자식마다 따로 쓴 파일을 읽을 때 합치고, 소스가 없어진 요청은 뺀다(nogpu · 컴파일 없음).
// 기록대로 컴파일해 셰이더 DDC 가 차는지는 ctest `ShaderCacheSubsystem.WarmFromRequestLog`(Test/Integration/Shader/RunShaderWarm.cmake)가 본다 — DDC 폴더를 케이스마다 가를 수 없어 여기서 컴파일하지 않는다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Content/CookJob.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderRequestLog.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderSourceResolver.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestShaderRequestLog )

using namespace sw;

namespace
{
    /** @struct ShaderRequestLogTestAccess @brief `ShaderRequestLog` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShaderRequestLogTestAccess
    {
        static constexpr const utf8* kMakeText = "makeText";
        static constexpr const utf8* kMergeText = "mergeText";
        static constexpr const utf8* kCollectDescs = "collectDescs";
        static constexpr const utf8* kReadFolder = "readFolder";
        static constexpr const utf8* kIsStale = "isStale";
        static constexpr const utf8* kAppendOtherBackends = "appendOtherBackends";

        static string                     makeText( const ShaderRequestLog& self ) { return test::ReflectedMethod<string()>::call( self, kMakeText ); }
        static expected<void>             mergeText( ShaderRequestLog& self, string_view text ) { return test::ReflectedMethod<expected<void>( string_view )>::call( self, kMergeText, text ); }
        static vector<ShaderCompileDesc>  collectDescs( const ShaderRequestLog& self ) { return test::ReflectedMethod<vector<ShaderCompileDesc>()>::call( self, kCollectDescs ); }
        static expected<ShaderRequestLog> readFolder( const AbsolutePath& folder, vector<AbsolutePath>* pOutListFile = nullptr ) { return test::ReflectedMethod<expected<ShaderRequestLog>( const AbsolutePath&, vector<AbsolutePath>* )>::callStatic<ShaderRequestLog>( kReadFolder, folder, pOutListFile ); }
        static bool                       isStale( const ShaderRequestLog& self, const ShaderCompileDesc& desc, uint64 currentDependencyKey ) { return test::ReflectedMethod<bool( const ShaderCompileDesc&, uint64 )>::call( self, kIsStale, desc, currentDependencyKey ); }
        static void                       appendOtherBackends( const ShaderRequestLog& self, vector<ShaderCompileDesc>& inoutList ) { test::ReflectedMethod<void( vector<ShaderCompileDesc>& )>::call( self, kAppendOtherBackends, inoutList ); }
    };

    /** @brief 의존 키를 보지 않는 케이스가 적는 키입니다. */
    constexpr uint64 kDependencyKey = 0x1234;

    ShaderCompileDesc makeRequestDesc( const utf8* pSource, RHIBackend format )
    {
        ShaderCompileDesc desc;
        desc._source       = ShaderSourceID{ pSource };
        desc._entryPoint   = "PSMain";
        desc._stage        = ShaderStage::Pixel;
        desc._targetFormat = format;
        return desc;
    }

    ShaderMacroDefine makeDefine( const utf8* pName, const utf8* pValue )
    {
        return ShaderMacroDefine{ string( pName ), string( pValue ) };
    }

    /** @brief 주 소스와 include 하나를 읽은 셰이더 컴파일의 의존 키입니다(`CookRecord::_key` 와 같은 계산 — `CookJob::computeKey`). */
    uint64 makeDependencyKey( string_view sourceText, string_view includeText )
    {
        const CookJobDesc jobDesc = CookJobDesc::makeShader( 1, "dx12", 0 );
        CookInput         source;
        source._type         = CookInputType::Asset;
        source._source       = "engine/shaders/surface/forward_lit.hlsl";
        source._contentHash  = ContentHash::computeBytesHash( { reinterpret_cast<const uint8*>( sourceText.data() ), sourceText.size() } );
        CookInput include    = source;
        include._source      = "engine/shaders/include/gpu_message.hlsli";
        include._contentHash = ContentHash::computeBytesHash( { reinterpret_cast<const uint8*>( includeText.data() ), includeText.size() } );
        return CookJob::computeKey( jobDesc, { source, include } );
    }
} // namespace

/**
 * @brief [ShaderRequestLogTest] 같은 요청은 한 번만 들고, 대상 형식이 다르거나 define 순서가 다르면 다른 요청이다
 * @details define 순서는 셰이더 DDC 키에 그대로 섞인다 — 기록이 순서를 바꾸면 데운 칸과 실행이 찾는 칸이 어긋난다.
 */
SW_TEST_CASE( ShaderRequestLogTest, DedupesPerFormatAndKeepsDefineOrder )
{
    ShaderRequestLog requestLog;
    SW_EXPECT_TRUE( requestLog.add( makeRequestDesc( "engine/shaders/surface/forward_lit.hlsl", RHIBackend::Vulkan ), kDependencyKey ) );
    SW_EXPECT_FALSE( requestLog.add( makeRequestDesc( "engine/shaders/surface/forward_lit.hlsl", RHIBackend::Vulkan ), kDependencyKey ) );
    SW_EXPECT_TRUE( requestLog.add( makeRequestDesc( "engine/shaders/surface/forward_lit.hlsl", RHIBackend::DirectX11 ), kDependencyKey ) );

    ShaderCompileDesc first   = makeRequestDesc( "engine/shaders/surface/forward_lit.hlsl", RHIBackend::DirectX11 );
    first._listDefine         = { makeDefine( "SW_A", "1" ), makeDefine( "SW_B", "2" ) };
    ShaderCompileDesc swapped = first;
    swapped._listDefine       = { makeDefine( "SW_B", "2" ), makeDefine( "SW_A", "1" ) };
    SW_EXPECT_TRUE( requestLog.add( first, kDependencyKey ) );
    SW_EXPECT_TRUE( requestLog.add( swapped, kDependencyKey ) );
    SW_EXPECT_EQUAL( size_t( 4 ), requestLog.size() );
}

/**
 * @brief [ShaderRequestLogTest] 글로 적고 다시 읽으면 같은 요청이 같은 글로 돌아오고, 다른 기록의 글을 읽으면 합집합이 된다(자식마다 따로 쓴 파일을 합치는 길)
 */
SW_TEST_CASE( ShaderRequestLogTest, TextRoundTripsAndMerges )
{
    ShaderCompileDesc withDefine = makeRequestDesc( "engine/shaders/surface/forward_lit.hlsl", RHIBackend::DirectX12 );
    withDefine._stage            = ShaderStage::Compute;
    withDefine._entryPoint       = "CSMain";
    withDefine._listDefine       = { makeDefine( "SW_SKINNED", "1" ), makeDefine( "SW_LAYERS", "4" ) };

    ShaderRequestLog first;
    (void)first.add( withDefine, kDependencyKey );
    (void)first.add( makeRequestDesc( "engine/shaders/surface/decal.hlsl", RHIBackend::OpenGL ), kDependencyKey );
    const string text = ShaderRequestLogTestAccess::makeText( first );

    ShaderRequestLog reread;
    SW_REQUIRE_TRUE( ShaderRequestLogTestAccess::mergeText( reread, text ).has_value() );
    SW_EXPECT_EQUAL( text, ShaderRequestLogTestAccess::makeText( reread ) );

    ShaderRequestLog other;
    (void)other.add( makeRequestDesc( "engine/shaders/surface/decal.hlsl", RHIBackend::OpenGL ), kDependencyKey );
    (void)other.add( makeRequestDesc( "engine/shaders/sprite/canvas.hlsl", RHIBackend::DirectX11 ), kDependencyKey );
    SW_REQUIRE_TRUE( ShaderRequestLogTestAccess::mergeText( other, text ).has_value() );
    SW_EXPECT_EQUAL( size_t( 3 ), other.size() );

    bool bFound = false;
    for ( const ShaderCompileDesc& desc : ShaderRequestLogTestAccess::collectDescs( reread ) )
    {
        if ( desc._targetFormat != RHIBackend::DirectX12 )
            continue;
        bFound = true;
        SW_EXPECT_EQUAL( withDefine._source.str(), desc._source.str() );
        SW_EXPECT_EQUAL( withDefine._entryPoint, desc._entryPoint );
        SW_EXPECT_TRUE( desc._stage == ShaderStage::Compute );
        SW_REQUIRE_TRUE( desc._listDefine.size() == 2 );
        SW_EXPECT_EQUAL( string( "SW_SKINNED" ), desc._listDefine[0]._name );
        SW_EXPECT_EQUAL( string( "4" ), desc._listDefine[1]._value );
        SW_EXPECT_FALSE( desc._enginePolicy.has_value() );
    }
    SW_EXPECT_TRUE( bFound );
}

/**
 * @brief [ShaderRequestLogTest] 요청을 만난 자리에서 하나씩 덧붙인 파일도 한 번에 쓴 파일과 같은 기록으로 읽힌다
 * @details 덧붙일 때마다 머리 줄이 다시 나온다. 실행이 크래시로 끝나도 앞서 만난 요청이 다음 굽기에 남는다.
 */
SW_TEST_CASE( ShaderRequestLogTest, AppendedRequestsReadAsOneLog )
{
    const ShaderCompileDesc first  = makeRequestDesc( "engine/shaders/surface/decal.hlsl", RHIBackend::OpenGL );
    const ShaderCompileDesc second = makeRequestDesc( "engine/shaders/surface/forward_lit.hlsl", RHIBackend::Vulkan );
    ShaderRequestLog        atOnce;
    (void)atOnce.add( first, kDependencyKey );
    (void)atOnce.add( second, kDependencyKey );

    string appended = ShaderRequestLog::makeAppendText( first, kDependencyKey );
    appended += ShaderRequestLog::makeAppendText( second, kDependencyKey );
    ShaderRequestLog reread;
    SW_REQUIRE_TRUE( ShaderRequestLogTestAccess::mergeText( reread, appended ).has_value() );
    SW_EXPECT_EQUAL( ShaderRequestLogTestAccess::makeText( atOnce ), ShaderRequestLogTestAccess::makeText( reread ) );
}

/**
 * @brief [ShaderRequestLogTest] 실행의 기록기는 시작한 뒤에 처음 만난 요청만 파일 하나에 적고, 작업 도메인 소스는 적지 않는다
 * @details 변이: 시작 전에도 적거나 같은 요청을 다시 적으면 파일 글이 달라지고, 작업 도메인을 거르지 않으면 요청 수가 셋이 된다.
 */
SW_TEST_CASE( ShaderRequestLogTest, RecorderWritesEachRequestOnceAfterStart )
{
    const AbsolutePath      folder = sw::test::TestRunner::makeScratchPath( "RecordedShaderRequests" );
    const ShaderCompileDesc first  = makeRequestDesc( "engine/shaders/surface/decal.hlsl", RHIBackend::OpenGL );
    const ShaderCompileDesc second = makeRequestDesc( "engine/shaders/surface/forward_lit.hlsl", RHIBackend::Vulkan );
    ShaderRequestRecorder   recorder;
    recorder.record( first, kDependencyKey ); // 시작 전이라 적지 않는다
    recorder.start( folder );
    recorder.record( second, kDependencyKey );
    recorder.record( second, kDependencyKey );
    recorder.record( first, kDependencyKey );
    recorder.record( makeRequestDesc( "scratch/shaders/material_graph/preview.hlsl", RHIBackend::Vulkan ), kDependencyKey );

    vector<AbsolutePath>             listFile;
    const expected<ShaderRequestLog> written = ShaderRequestLogTestAccess::readFolder( folder, &listFile );
    SW_REQUIRE_TRUE( written.has_value() );
    SW_EXPECT_EQUAL( size_t( 2 ), written->size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), listFile.size() );
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( listFile[0], text ).has_value() );
    string expectedText = ShaderRequestLog::makeAppendText( second, kDependencyKey );
    expectedText += ShaderRequestLog::makeAppendText( first, kDependencyKey );
    SW_EXPECT_EQUAL( expectedText, text );
}

/**
 * @brief [ShaderRequestLogTest] 머리 줄이 다르거나 줄 하나가 틀리면(의존 키가 없는 새 형식 줄 포함) 오류이고, 그 글의 다른 줄도 더하지 않는다
 * @details 판이 다른 기록을 일부만 읽으면 데우기가 무엇을 빠뜨렸는지 알 수 없다.
 */
SW_TEST_CASE( ShaderRequestLogTest, RejectsWrongHeaderOrBadLineWithoutPartialAdd )
{
    ShaderRequestLog requestLog;
    (void)requestLog.add( makeRequestDesc( "engine/shaders/surface/decal.hlsl", RHIBackend::Vulkan ), kDependencyKey );

    string badLine{ ShaderRequestLog::kHeaderLine };
    badLine += "\nvk\tps\tengine/shaders/canvas.hlsl\tPSMain\t#0000000000001234\nnot-a-format\tps\tengine/shaders/canvas.hlsl\tPSMain\t#0000000000001234\n";
    SW_EXPECT_FALSE( ShaderRequestLogTestAccess::mergeText( requestLog, badLine ).has_value() );
    string noKey{ ShaderRequestLog::kHeaderLine };
    noKey += "\nvk\tps\tengine/shaders/canvas.hlsl\tPSMain\n";
    SW_EXPECT_FALSE( ShaderRequestLogTestAccess::mergeText( requestLog, noKey ).has_value() );
    SW_EXPECT_FALSE( ShaderRequestLogTestAccess::mergeText( requestLog, "SW shader request log 0\n" ).has_value() );
    SW_EXPECT_FALSE( ShaderRequestLogTestAccess::mergeText( requestLog, "SW shader request log 1\nvk\tps\tengine/shaders/canvas.hlsl\tPSMain\n" ).has_value() ); // 의존 키가 없던 옛 판
    SW_EXPECT_FALSE( ShaderRequestLogTestAccess::mergeText( requestLog, "" ).has_value() );
    SW_EXPECT_EQUAL( size_t( 1 ), requestLog.size() );
}

/**
 * @brief [ShaderRequestLogTest] 폴더 읽기는 그 폴더의 기록 파일(`*.shaderrequests`)만 합치고, 폴더가 없으면 빈 기록이다(첫 실행 — 데울 것이 없다)
 */
SW_TEST_CASE( ShaderRequestLogTest, ReadFolderMergesChildFiles )
{
    const AbsolutePath               folder  = sw::test::TestRunner::makeScratchPath( "ShaderRequests" );
    const expected<ShaderRequestLog> missing = ShaderRequestLogTestAccess::readFolder( folder.join( "none" ) );
    SW_REQUIRE_TRUE( missing.has_value() );
    SW_EXPECT_EQUAL( size_t( 0 ), missing->size() );

    ShaderRequestLog dx11Child;
    (void)dx11Child.add( makeRequestDesc( "engine/shaders/surface/decal.hlsl", RHIBackend::DirectX11 ), kDependencyKey );
    ShaderRequestLog vkChild;
    (void)vkChild.add( makeRequestDesc( "engine/shaders/surface/decal.hlsl", RHIBackend::Vulkan ), kDependencyKey );
    (void)vkChild.add( makeRequestDesc( "engine/shaders/surface/decal.hlsl", RHIBackend::DirectX11 ), kDependencyKey ); // 백엔드를 바꾼 자식 — 다른 자식과 겹친다
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( folder ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "Scenario.hub.dx11.shaderrequests" ), ShaderRequestLogTestAccess::makeText( dx11Child ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "Scenario.hub.vk.shaderrequests" ), ShaderRequestLogTestAccess::makeText( vkChild ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( folder.join( "notes.txt" ), "not a request log" ).has_value() );

    vector<AbsolutePath>             listFile;
    const expected<ShaderRequestLog> merged = ShaderRequestLogTestAccess::readFolder( folder, &listFile );
    SW_REQUIRE_TRUE( merged.has_value() );
    SW_EXPECT_EQUAL( size_t( 2 ), merged->size() );
    SW_EXPECT_EQUAL( size_t( 2 ), listFile.size() ); // 굽기가 합친 뒤 지울 파일이다 — 기록이 아닌 파일은 들지 않는다
}

/**
 * @brief [ShaderRequestLogTest] 한 백엔드가 적은 요청은 이 플랫폼의 모든 검증 백엔드 판으로 늘고, 이미 기록에 있거나 앞에서 더한 판은 두 번 들지 않는다
 * @details 변이: 중복을 거르지 않으면 같은 변형이 묶음에 둘 들어 같은 캐시 파일을 함께 쓴다(`ShaderCompiler::compileBatch` 의 계약).
 */
SW_TEST_CASE( ShaderRequestLogTest, RequestSpreadsToEveryScenarioBackend )
{
    const span<const RHIBackend> listBackend = RHIAvailability::getScenarioBackends();
    ShaderRequestLog             requestLog;
    for ( const RHIBackend backend : listBackend )
    {
        (void)requestLog.add( makeRequestDesc( "engine/shaders/surface/decal.hlsl", backend ), kDependencyKey );
    }
    (void)requestLog.add( makeRequestDesc( "engine/shaders/surface/forward_lit.hlsl", listBackend.front() ), kDependencyKey );

    vector<ShaderCompileDesc> listDesc = ShaderRequestLogTestAccess::collectDescs( requestLog );
    SW_REQUIRE_EQUAL( listBackend.size() + 1, listDesc.size() );
    ShaderRequestLogTestAccess::appendOtherBackends( requestLog, listDesc );
    SW_EXPECT_EQUAL( listBackend.size() * 2, listDesc.size() );
}

/**
 * @brief [ShaderRequestLogTest] 소스가 없어진 요청은 빠지고 그 소스가 한 번 적힌다 — 기록은 지난 실행의 것이라 그 뒤에 지운 셰이더가 남을 수 있다
 */
SW_TEST_CASE( ShaderRequestLogTest, RemoveMissingSourcesSkipsGoneSources )
{
    const optional<ShaderSourceResolver> resolver = ShaderSourceResolver::make( engine::EngineScopeUtil::getSubsystem<AssetPaths>() );
    SW_REQUIRE_TRUE( resolver.has_value() );
    vector<ShaderCompileDesc> listDesc = {
        makeRequestDesc( "engine/shaders/gpu/gpu_nan_check.hlsl", RHIBackend::DirectX12 ),
        makeRequestDesc( "engine/shaders/removed_since_last_run.hlsl", RHIBackend::DirectX12 ),
        makeRequestDesc( "engine/shaders/removed_since_last_run.hlsl", RHIBackend::Vulkan ),
    };
    vector<string> listMissing;
    ShaderRequestLog::removeMissingSources( listDesc, *resolver, listMissing );
    SW_REQUIRE_TRUE( listDesc.size() == 1 );
    SW_EXPECT_EQUAL( string( "engine/shaders/gpu/gpu_nan_check.hlsl" ), listDesc[0]._source.str() );
    SW_REQUIRE_TRUE( listMissing.size() == 1 );
    SW_EXPECT_EQUAL( string( "engine/shaders/removed_since_last_run.hlsl" ), listMissing[0] );
}

/**
 * @brief [ShaderRequestLogTest] 주 소스는 그대로이고 include 만 바뀐 뒤 진 요청은 낡은 요청이고, 의존 입력이 기록 때와 같은데 진 요청은 실패다
 * @details 의존 키는 주 소스와 연 include 의 내용 해시로 셈한다(`CookRecord::_key`). 주 소스만 보던 판정은 include 를 바꾼 묶음의 옛 define 조합을 실패로 셌다.
 *          같은 요청을 여러 파일이 다른 키로 적었으면 하나라도 맞으면 낡지 않았다.
 */
SW_TEST_CASE( ShaderRequestLogTest, IncludeOnlyChangeIsStale )
{
    const ShaderCompileDesc desc        = makeRequestDesc( "engine/shaders/surface/forward_lit.hlsl", RHIBackend::DirectX12 );
    const uint64            recordedKey = makeDependencyKey( "#include \"gpu_message.hlsli\"\n", "// old header\n" );
    const uint64            includeKey  = makeDependencyKey( "#include \"gpu_message.hlsli\"\n", "#error \"new check\"\n" );
    SW_REQUIRE_TRUE( recordedKey != includeKey );

    ShaderRequestLog recorded;
    (void)recorded.add( desc, recordedKey );
    ShaderRequestLog reread;
    SW_REQUIRE_TRUE( ShaderRequestLogTestAccess::mergeText( reread, ShaderRequestLogTestAccess::makeText( recorded ) ).has_value() );
    SW_EXPECT_TRUE( ShaderRequestLogTestAccess::isStale( reread, desc, includeKey ) );
    SW_EXPECT_FALSE( ShaderRequestLogTestAccess::isStale( reread, desc, recordedKey ) );
    SW_EXPECT_FALSE( ShaderRequestLogTestAccess::isStale( reread, desc, 0 ) );                                                                                      // 입력을 풀기 전에 진 컴파일
    SW_EXPECT_FALSE( ShaderRequestLogTestAccess::isStale( reread, makeRequestDesc( "engine/shaders/surface/forward_lit.hlsl", RHIBackend::Vulkan ), includeKey ) ); // 기록에 없는 요청

    ShaderRequestLog newer;
    (void)newer.add( desc, includeKey );
    SW_REQUIRE_TRUE( ShaderRequestLogTestAccess::mergeText( reread, ShaderRequestLogTestAccess::makeText( newer ) ).has_value() );
    SW_EXPECT_FALSE( ShaderRequestLogTestAccess::isStale( reread, desc, includeKey ) );
    SW_EXPECT_EQUAL( size_t( 1 ), reread.size() );
}

SW_TEST_FILE_END()
