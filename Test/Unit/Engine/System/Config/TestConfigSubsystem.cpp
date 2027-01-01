// ConfigManagerTest — 설정 표의 열쇠(타입), 필수 · 선택 설정의 없음(폴백 없음), 제자리 다시 읽기와 알림, 틀린 파일의 키 이름 보고, 플랫폼 · 품질 단계 층, 기동 설정 칸 · 게임 이름 검사(nogpu).
// 여기서 잘못되면 증상이 "창 크기 · VSync · 에셋 검색 우선순위가 조용히 기본값이 된다" 라서, 실행해 보고도 원인을 짚기 어렵다.
// 상대 경로는 프로젝트 루트 아래 한 곳뿐이라(`ConfigReader::resolveConfigPath`) 옛 루트 지정(`setRootDirectory`) 케이스는 없다.
#include "pch.h"

#include "Core/Concurrency/thread.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"
#include "Engine/System/Config/BakedEngineConfig.h"
#include "Engine/System/Config/ConfigFileID.h"
#include "Engine/System/Config/ConfigReader.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/EngineDefaultSettings.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/System/Config/Serialization/PlatformConfigOverride.h"

#include "sw/config/ConfigConstants.h"
#include "sw/config/ShippingHostDefaults.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Engine/System/Config/ConfigSubsystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestConfigSubsystem )

using namespace sw;

namespace
{
    /**
     * @brief 바탕 층 파일(구성 때 베이크한 `EngineConfig.json` 사본)을 문서로 엽니다.
     * @details `EngineConfig` 는 값이 파일에만 있어 일부 키만 적은 JSON 은 범위 검사에서 진다 — 테스트도 온전한 파일에서 시작한다.
     */
    [[nodiscard]] bool openEngineConfigDocument( JSONDocument& outDocument )
    {
        return outDocument.parse( shipping_host::kEngineConfigJSON, "EngineConfig.json (configure-time copy)" );
    }

    /** @brief 바탕 층 사본에서 창 크기만 바꾼 JSON 입니다. 사본이 읽히지 않으면 빈 글입니다(부르는 쪽의 읽기가 실패한다). */
    string makeEngineConfigJSON( uint32 width, uint32 height )
    {
        JSONDocument document;
        if ( openEngineConfigDocument( document ) == false )
            return string();
        const JSONValue window = document.getRoot().get( "_window" );
        window.set( "_width" ).setUint( width );
        window.set( "_height" ).setUint( height );
        return document.dump().value_or( string() ); // 못 쓰면 빈 글 - 부르는 쪽의 읽기가 실패한다
    }

    /** @brief 바탕 층 사본에서 창 크기와 `_render._shadowLocalCullSlotLimit` 를 바꾼 JSON 입니다. 다시 읽기가 덮는 칸(`_render`)을 바꾼다. */
    string makeEngineConfigJSONWithCullLimit( uint32 width, uint32 height, uint32 limit )
    {
        JSONDocument document;
        if ( document.parse( makeEngineConfigJSON( width, height ), "cull limit" ) == false )
            return string();
        document.getRoot().get( "_render" ).set( "_shadowLocalCullSlotLimit" ).setUint( limit );
        return document.dump().value_or( string() ); // 못 쓰면 빈 글 - 부르는 쪽의 읽기가 실패한다
    }

    /** @brief 틀린 설정 한 줄 — 온전한 바탕 층 사본의 맨 위에 넣을 키와 값, 그리고 나와야 할 로그 id 입니다. */
    struct InvalidEngineConfigKey
    {
        const utf8* _pKey;
        float64     _value;
        const utf8* _pExpectedID;
    };

    const InvalidEngineConfigKey kArrInvalidEngineConfigKey[] = {
        {"_maxFrameDeltaTme", 0.2,     "Serialization.OrphanValue"}, // 모르는 키
        {  "_fixedDeltaTime", 0.0, "Serialization.ValueOutOfRange"}, // Min 밖
    };

    /** @brief 섹션 칸 하나를 바꾼 설정 — 칸 하나는 범위 안이지만 짝 칸과 어긋난다. 바탕 층 값은 주석에 적었다. */
    struct CrossFieldEngineConfigCase
    {
        const utf8* _pSection;
        const utf8* _pKey;
        float64     _value;
        const utf8* _pExpectedID;
    };

    const CrossFieldEngineConfigCase kArrCrossFieldEngineConfigCase[] = {
        { "_audio",              "_reopenMaxDelay", 500.0,          "AudioSettings.ReopenMaxBelowFirst"}, // 첫 간격 1000 ms
        {"_render",         "_taaMinHistoryWeight",  0.95,       "RenderSettings.TAAMinHistoryAboveMax"}, // 기록 비율 0.9
        {"_render",     "_autoExposureHighPercent",   5.0,    "RenderSettings.AutoExposurePercentOrder"}, // 하한 10 %
        {"_render", "_autoExposureHistogramLogMax", -12.0,  "RenderSettings.AutoExposureHistogramOrder"}, // 아래 끝 -10
        { "_input",     "_uiStickReleaseMagnitude",   0.5, "InputSettings.StickReleaseNotBelowNavigate"}, // 누름 0.5
        { "_input",       "_triggerPressThreshold",  0.05, "InputSettings.TriggerPressNotAboveDeadzone"}, // 데드존 0.05
        { "_input",               "_navRepeatRate",   0.5,      "InputSettings.NavRepeatRateAboveDelay"}, // 지연 0.4 s
    };
} // namespace

/**
 * @brief [ConfigManagerTest] 설정 표의 열쇠가 타입인지 검증
 * @details 호출부가 이름(`hashed_string( "EngineConfig" )`)을 손으로 적어 넘기지 않으므로 철자가 어긋날 자리가 없고,
 *          다른 타입을 물으면 그 타입이 없다고 답한다.
 */
SW_TEST_CASE( ConfigManagerTest, ConfigTableIsKeyedByType )
{
    ConfigSubsystem manager;

    SW_EXPECT_NULL( manager.getConfig<EngineConfig>() );
    SW_EXPECT_NULL( manager.getConfig<GameConfig>() );

    SW_REQUIRE_TRUE( ConfigSubsystemTestAccess::loadConfigText<EngineConfig>( manager, makeEngineConfigJSON( 1600, 900 ) ) );

    EngineConfig* pEngineConfig = manager.getConfig<EngineConfig>();
    SW_REQUIRE_NOT_NULL( pEngineConfig );
    SW_EXPECT_EQUAL( 1600u, pEngineConfig->_window._width );

    // 다른 설정 타입은 아직 없다 — 같은 표에 섞이지 않는다.
    SW_EXPECT_NULL( manager.getConfig<GameConfig>() );

    // 다시 읽어도 같은 객체다. 엔진 설정은 `_render` 만 덮고 다른 칸(창 크기)은 다시 시작할 때까지 그대로 둔다(워커가 울타리 없이 읽는다).
    SW_EXPECT_LOG( "Config.ReloadNeedsRestart" );
    SW_REQUIRE_TRUE( ConfigSubsystemTestAccess::loadConfigText<EngineConfig>( manager, makeEngineConfigJSON( 800, 600 ) ) );
    SW_EXPECT_TRUE( manager.getConfig<EngineConfig>() == pEngineConfig );
    SW_EXPECT_EQUAL( 1600u, pEngineConfig->_window._width );
}

/**
 * @brief [ConfigManagerTest] 필수 설정 파일이 없으면 실패하고, 베이크한 JSON · C++ 기본값으로 대신하지 않는다
 * @details 설정이 없는데 서는 것은 값이 어디서 왔는지 아무도 모르는 상태다.
 */
SW_TEST_CASE( ConfigManagerTest, MissingRequiredFileFails )
{
    const AbsolutePath missingPath = test::TestRunner::makeScratchPath( "config_that_does_not_exist.json" ); // 케이스 폴더는 비어 있다 — 만들지 않는다

    // 1) 필수 설정은 파일이 없으면 nullptr 이다. 값이 파일에만 있는 EngineConfig 도, 헤더에 기본값이 있는 GameConfig 도 같다.
    SW_EXPECT_LOG( "Config.RequiredMissing" );
    {
        ConfigSubsystem manager;
        SW_EXPECT_NULL( manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( missingPath.str() ) ) );
        SW_EXPECT_NULL( manager.getConfig<EngineConfig>() );
    }
    {
        ConfigSubsystem manager;
        SW_EXPECT_NULL( manager.loadHostConfig<GameConfig>( ConfigSource::makeFromDisk( missingPath.str() ) ) );
        SW_EXPECT_NULL( manager.getConfig<GameConfig>() );
    }

    // 2) 베이크한 JSON 은 출처를 명시한 때만 읽는다(Shipping 의 길).
    {
        ConfigSubsystem manager;
        const string    baked         = makeEngineConfigJSON( 640, 480 );
        EngineConfig*   pEngineConfig = manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromBaked( baked.c_str() ) );
        SW_REQUIRE_NOT_NULL( pEngineConfig );
        SW_EXPECT_EQUAL( 640u, pEngineConfig->_window._width );
    }

    // 3) 깨진 JSON 은 로드 실패다 — 절반만 채워 넣지 않는다.
    SW_EXPECT_LOG( "JSON.ParseError" );
    SW_EXPECT_LOG( "Serialization.NotRead" );
    {
        ConfigSubsystem manager;
        SW_EXPECT_FALSE( ConfigSubsystemTestAccess::loadConfigText<EngineConfig>( manager, string( "{ this is not json" ) ) );
        SW_EXPECT_NULL( manager.getConfig<EngineConfig>() );
    }
}

/**
 * @brief [ConfigManagerTest] 형식 있는 읽기가 틀린 칸에서 지면 대상은 읽기 전 값 그대로다
 * @details 맞는 칸(창 크기)을 먼저 적고 모르는 키를 뒤에 둔 글이다. 대상에 바로 읽으면 창 크기만 바뀐 반쯤 찬 값이 남는다.
 */
SW_TEST_CASE( ConfigManagerTest, FailedTypedReadKeepsTheTarget )
{
    EngineConfig config;
    SW_REQUIRE_TRUE( ConfigReader::readConfigJSON( config, makeEngineConfigJSON( 1600, 900 ), "first" ) );

    JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( makeEngineConfigJSON( 800, 600 ), "second" ) );
    document.getRoot().set( "_windw" ).setUint( 1 );
    const string badJSON = document.dump().value_or( string() );

    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    SW_EXPECT_FALSE( ConfigReader::readConfigJSON( config, badJSON, "second" ) );
    SW_EXPECT_EQUAL( 1600u, config._window._width );
    SW_EXPECT_EQUAL( 900u, config._window._height );
}

/**
 * @brief [ConfigManagerTest] 파일에서 읽은 설정은 경로로 다시 읽히고, 객체는 그대로(포인터 유효) 값만 바뀌며 알림이 간다
 * @details 에디터가 `Config/` 를 감시해 바뀐 파일을 `reloadConfigFile` 로 넘긴다. 새 객체로 바꾸면 기동 때 받아 둔 포인터
 *          (`Engine::_pEngineConfig`)가 댕글링이 된다. 깨진 JSON 은 이전 값을 지키고, 모르는 경로는 아무것도 하지 않는다.
 */
SW_TEST_CASE( ConfigManagerTest, ReloadConfigFileUpdatesInPlaceAndNotifies )
{
    const AbsolutePath path = test::TestRunner::makeScratchPath( "ReloadEngineConfig.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, makeEngineConfigJSON( 800, 600 ) ).has_value() );

    ConfigSubsystem manager;
    SW_REQUIRE_TRUE( ConfigSubsystemTestAccess::loadConfig<EngineConfig>( manager, path.str() ) );
    const EngineConfig* pBefore = manager.getConfig<EngineConfig>();
    SW_REQUIRE_NOT_NULL( pBefore );
    SW_EXPECT_EQUAL( size_t( 1 ), manager.collectFileSources().size() );

    uint32             notifyCount{ 0 };
    hashed_string      notifiedType{};
    const Subscription reloadSubscription = manager.onConfigReloaded().add( SW_DELEGATE_LAMBDA( Delegate<void( const hashed_string& )>, [&notifyCount, &notifiedType]( const hashed_string& typeName )
    {
        ++notifyCount;
        notifiedType = typeName;
    } ) );

    SW_REQUIRE_TRUE( FileUtil::writeFile( path, makeEngineConfigJSONWithCullLimit( 800, 600, 7 ) ).has_value() );
    SW_EXPECT_TRUE( manager.reloadConfigFile( path.str() ) == ReloadResult::Reloaded );
    SW_EXPECT_TRUE_MSG( manager.getConfig<EngineConfig>() == pBefore, "the reload replaced the config object (a kept pointer dangles)" );
    SW_EXPECT_EQUAL( 7u, pBefore->_render._shadowLocalCullSlotLimit );
    SW_EXPECT_EQUAL( 1u, notifyCount );
    SW_EXPECT_TRUE( notifiedType == EngineConfig::StaticType()->_fullyQualifiedName );

    // `_render` 밖 칸(창 크기)은 덮지 않고 다시 시작하라고 경고한다 — 워커가 울타리 없이 읽는 목록 · 문자열이 함께 풀리지 않게.
    // 한계 값은 그대로 두어 아래 깨진 JSON 판정이 앞 값(7)을 본다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, makeEngineConfigJSONWithCullLimit( 1024, 768, 7 ) ).has_value() );
    SW_EXPECT_LOG( "Config.ReloadNeedsRestart" );
    SW_EXPECT_TRUE( manager.reloadConfigFile( path.str() ) == ReloadResult::Reloaded );
    SW_EXPECT_EQUAL( 800u, pBefore->_window._width );
    SW_EXPECT_EQUAL( 7u, pBefore->_render._shadowLocalCullSlotLimit );
    SW_EXPECT_EQUAL( 2u, notifyCount );

    // 모르는 경로는 아무것도 하지 않는다.
    SW_EXPECT_TRUE( manager.reloadConfigFile( test::TestRunner::makeScratchPath( "Other.json" ).str() ) == ReloadResult::NotTracked );
    // 깨진 JSON 은 이전 값을 지킨다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, "{ \"_window\": { \"_width\": " ).has_value() );
    SW_EXPECT_LOG( "JSON.ParseError" );
    SW_EXPECT_LOG( "Config.BaseLayerNotObject" ); // 바탕 합치기(`readConfigText`)가 엄격 읽기보다 먼저 거절한다
    SW_EXPECT_LOG( "Config.ReloadInvalid" );
    SW_EXPECT_TRUE( manager.reloadConfigFile( path.str() ) == ReloadResult::Failed );
    SW_EXPECT_EQUAL( 7u, pBefore->_render._shadowLocalCullSlotLimit );
    SW_EXPECT_EQUAL( 2u, notifyCount );
}

/** @brief [ConfigManagerTest] 다시 읽기는 바뀐 파일에 기대는 설정 하나만 덮고 그 형식만 알린다 — 게임 프리셋도 같은 길로 제자리에서 읽힌다 */
SW_TEST_CASE( ConfigManagerTest, ReloadTouchesOnlyTheConfigOfTheChangedFile )
{
    const AbsolutePath enginePath = test::TestRunner::makeScratchPath( "ReloadBothEngineConfig.json" );
    const AbsolutePath gamePath   = test::TestRunner::makeScratchPath( "ReloadBothGameConfig.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( enginePath, makeEngineConfigJSON( 800, 600 ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( gamePath, R"({ "_packRoot": "game", "_gameName": "first" })" ).has_value() );

    ConfigSubsystem   manager;
    const GameConfig* pGameConfig = manager.loadHostConfig<GameConfig>( ConfigSource::makeFromDisk( gamePath.str() ) );
    SW_REQUIRE_NOT_NULL( pGameConfig );
    SW_REQUIRE_NOT_NULL( manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( enginePath.str() ) ) );
    vector<hashed_string> listNotified;
    const Subscription    reloadSubscription = manager.onConfigReloaded().add( SW_DELEGATE_LAMBDA( Delegate<void( const hashed_string& )>, [&listNotified]( const hashed_string& typeName )
    {
        listNotified.push_back( typeName );
    } ) );

    SW_REQUIRE_TRUE( FileUtil::writeFile( gamePath, R"({ "_packRoot": "game", "_gameName": "second" })" ).has_value() );
    SW_EXPECT_TRUE( manager.reloadConfigFile( gamePath.str() ) == ReloadResult::Reloaded );
    SW_EXPECT_TRUE( manager.getConfig<GameConfig>() == pGameConfig );
    SW_EXPECT_EQUAL( string( "second" ), pGameConfig->_gameName );
    SW_REQUIRE_EQUAL( size_t( 1 ), listNotified.size() );
    SW_EXPECT_TRUE( listNotified[0] == GameConfig::StaticType()->_fullyQualifiedName );
}

/**
 * @brief [ConfigManagerTest] 구운 엔진 설정 사본에서 섹션 하나만 읽는다 — 설정 표가 서기 전 기동(에셋 검색 순서)이 이 입구로 읽고, 없는 섹션은 기본값이 아니라 오류다
 */
SW_TEST_CASE( ConfigManagerTest, BakedSectionReadsAloneAndMissingSectionFails )
{
    const expected<AssetSearchSettings> search = BakedEngineConfig::readSection<AssetSearchSettings>( "_assetSearch" );
    SW_REQUIRE_TRUE( search.has_value() );
    SW_EXPECT_FALSE( search->_listAssetSearchPriority.empty() );
    SW_EXPECT_FALSE( BakedEngineConfig::readSection<AssetSearchSettings>( "_assetSerach" ).has_value() );
}

/**
 * @brief [ConfigManagerTest] 틀린 설정 파일은 기본값으로 떨어지지 않고 nullptr — 모르는 키 · 범위 밖 값을 이름으로 알린다
 * @details 베이크한 사본으로 조용히 떨어지면 고친 값이 무시된 것을 아무도 모른다. 파일이 없을 때도 같다(`MissingRequiredFileFails`).
 *          틀린 줄 하나만 보려고 온전한 바탕 층 사본에 그 줄을 더한다(일부 키만 적으면 빠진 키의 범위 오류가 섞인다).
 */
SW_TEST_CASE_EACH( ConfigManagerTest, InvalidFileStopsAndNamesTheKey, kArrInvalidEngineConfigKey )
{
    JSONDocument document;
    SW_REQUIRE_TRUE( openEngineConfigDocument( document ) );
    document.getRoot().set( param._pKey ).setFloat( param._value );
    const AbsolutePath     path = test::TestRunner::makeScratchPath( "InvalidEngineConfig.json" );
    const expected<string> text = document.dump();
    SW_REQUIRE_TRUE( text.has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( path, *text ).has_value() );

    SW_EXPECT_LOG( param._pExpectedID );
    ConfigSubsystem manager;
    SW_EXPECT_TRUE_MSG( manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( path.str() ) ) == nullptr, param._pKey );
    SW_EXPECT_NULL( manager.getConfig<EngineConfig>() );
}

/**
 * @brief [ConfigManagerTest] 기본 렌더 파이프라인 칸이 없거나 계열 밖 파일이면 엔진 설정 읽기가 진다(계열의 앞 파일로 대신하지 않는다)
 * @details 변이: `RenderSettings::validate` 가 계열을 보지 않으면 계열 밖 파일이 읽혀 첫 단언이 진다. 칸의 `Required` 를 빼면 둘째 단언이 진다.
 */
SW_TEST_CASE( ConfigManagerTest, DefaultRenderPipelineMustBeAFamilyFile )
{
    JSONDocument document;
    SW_REQUIRE_TRUE( openEngineConfigDocument( document ) );
    document.getRoot().get( "_render" ).set( "_defaultRenderPipeline" ).setString( "engine/pipelines/forward/forward_2d_pipeline.xml" );
    const expected<string> outside = document.dump();
    SW_REQUIRE_TRUE( outside.has_value() );
    SW_EXPECT_LOG( "RenderSettings.DefaultPipelineNotInFamily" );
    EngineConfig config;
    SW_EXPECT_FALSE( ConfigReader::readConfigJSON( config, *outside, "outside" ) );

    // 칸 이름을 바꿔 칸을 뺀다(문서 API 에 키 지우기가 없다).
    const string_view key      = "\"_defaultRenderPipeline\"";
    const size_t      keyIndex = outside->find( key.data() );
    SW_REQUIRE_TRUE( keyIndex != string::npos );
    string missing = outside->substr( 0, keyIndex );
    missing.append( "\"_unusedRenderPipeline\"" );
    missing.append( outside->substr( keyIndex + key.size() ) );
    SW_EXPECT_LOG( "Serialization.RequiredMissing" );
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    SW_EXPECT_FALSE( ConfigReader::readConfigJSON( config, missing, "missing" ) );
}

/**
 * @brief [ConfigManagerTest] 계열을 보는 차례는 기본 파일이 먼저이고 나머지는 목록 차례다(같은 파일을 두 번 보지 않는다)
 * @details 변이: `RenderSettings::makePipelineOrder` 가 목록 차례만 따르면 앞 단언이, 기본 파일을 목록에서 빼지 않으면 수 단언이 진다.
 */
SW_TEST_CASE( ConfigManagerTest, PipelineOrderStartsWithTheDefaultFile )
{
    JSONDocument document;
    SW_REQUIRE_TRUE( openEngineConfigDocument( document ) );
    document.getRoot().get( "_render" ).set( "_defaultRenderPipeline" ).setString( "engine/pipelines/forward/forward_prepass_pipeline.xml" ); // 목록의 끝 파일
    const expected<string> text = document.dump();
    SW_REQUIRE_TRUE( text.has_value() );
    EngineConfig config;
    SW_REQUIRE_TRUE( ConfigReader::readConfigJSON( config, *text, "order" ) );
    const vector<string_view> listPath = config._render.makePipelineOrder();
    SW_REQUIRE_EQUAL( config._render._listRenderPipeline.size(), listPath.size() );
    SW_EXPECT_EQUAL( string( "engine/pipelines/forward/forward_prepass_pipeline.xml" ), string( listPath.front() ) );
    SW_EXPECT_EQUAL( config._render._listRenderPipeline.front().get(), string( listPath[1] ) );
}

/**
 * @brief [ConfigManagerTest] 짝 칸의 순서가 어긋난 엔진 설정은 읽기가 진다(오디오 백오프 · TAA · 자동 노출 · 입력 문턱)
 * @details TAA · 자동 노출 값은 쿠킹 define 으로 셰이더에 그대로 가고 입력 문턱은 판정에 바로 쓰여, 읽기가 거절하지 않으면 어긋난 채 돈다.
 *          변이: `EngineConfig::validate` 에서 섹션의 `validate` 를 하나 빼면 그 섹션의 줄이 진다.
 */
SW_TEST_CASE_EACH( ConfigManagerTest, CrossFieldRuleStopsTheRead, kArrCrossFieldEngineConfigCase )
{
    JSONDocument document;
    SW_REQUIRE_TRUE( openEngineConfigDocument( document ) );
    document.getRoot().get( param._pSection ).set( param._pKey ).setFloat( param._value );
    const expected<string> text = document.dump();
    SW_REQUIRE_TRUE( text.has_value() );
    SW_EXPECT_LOG( param._pExpectedID );
    EngineConfig config;
    SW_EXPECT_FALSE_MSG( ConfigReader::readConfigJSON( config, *text, "cross-field" ), param._pKey );
}

/**
 * @brief [ConfigManagerTest] 상태 하나의 크기 상한(`_netSendThrottle._maxObjectStateBytes`)은 비신뢰 메시지 하나 이상, 와이어가 나를 수 있는 크기 이하일 때만 읽힌다.
 *        나눠 보내는 상태 전체의 상한(`_maxSplitStateBytes`)은 조각 하나보다 크고 비트 스트림 하나에 드는 크기일 때만 읽힌다
 */
SW_TEST_CASE( ConfigManagerTest, StateLimitsStayInsideTheWireRange )
{
    struct LimitCase
    {
        const utf8* _pKey;
        int32 NetSendThrottleSettings::* _pField;
        int32                            _min;
        int32                            _max;
    };
    constexpr LimitCase kArrCase[] = {
        { "_maxObjectStateBytes", &NetSendThrottleSettings::_maxObjectStateBytes, NetSendThrottleSettings::kMinObjectStateLimit, NetSendThrottleSettings::kMaxObjectStateLimit },
        {  "_maxSplitStateBytes",  &NetSendThrottleSettings::_maxSplitStateBytes,  NetSendThrottleSettings::kMinSplitStateLimit,  NetSendThrottleSettings::kMaxSplitStateLimit },
    };
    for ( const LimitCase& limitCase : kArrCase )
    {
        const auto read = [&limitCase]( int32 limit, EngineConfig& outConfig )
        {
            JSONDocument document;
            SW_EXPECT_TRUE( openEngineConfigDocument( document ) );
            document.getRoot().get( "_netSendThrottle" ).set( limitCase._pKey ).setUint( static_cast<uint32>( limit ) );
            const expected<string> text = document.dump();
            return text.has_value() && ConfigReader::readConfigJSON( outConfig, *text, "state limit" );
        };
        EngineConfig config;
        for ( const int32 valid : { limitCase._min, limitCase._max } )
        {
            SW_EXPECT_TRUE_MSG( read( valid, config ), limitCase._pKey );
            SW_EXPECT_EQUAL( valid, config._netSendThrottle.*limitCase._pField );
        }
        for ( const int32 invalid : { 0, limitCase._min - 1, limitCase._max + 1 } )
        {
            SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
            SW_EXPECT_FALSE_MSG( read( invalid, config ), limitCase._pKey );
        }
    }
}

/**
 * @brief [ConfigManagerTest] 패치 서명 정책이 없거나 키 칸과 어긋나면 읽기가 진다 — 빈 키 칸이 서명 확인을 조용히 끄지 않는다
 * @details 변이: `None` 을 받아들이면 첫 줄이, `Signed` 에서 키 길이를 보지 않으면 셋째 줄이 진다.
 */
SW_TEST_CASE( ConfigManagerTest, PatchSignaturePolicyMustMatchTheKeys )
{
    constexpr const utf8* kKeyHex = "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
    struct PolicyCase
    {
        const utf8* _pPolicy;
        const utf8* _pKeyXHex;
        const utf8* _pKeyYHex;
        const utf8* _pExpectedID; ///< nullptr 이면 읽혀야 한다
    };
    const PolicyCase arrCase[] = {
        {    "None",      "",      "", "EngineConfig.PatchSignaturePolicyMissing"},
        {"Unsigned", kKeyHex, kKeyHex,       "EngineConfig.PatchKeyWithoutSigned"},
        {  "Signed", kKeyHex,      "",             "EngineConfig.PatchKeyInvalid"},
        {  "Signed", kKeyHex, kKeyHex,                                    nullptr},
    };
    for ( const PolicyCase& policyCase : arrCase )
    {
        JSONDocument document;
        SW_REQUIRE_TRUE( openEngineConfigDocument( document ) );
        document.getRoot().set( "_patchSignaturePolicy" ).setString( policyCase._pPolicy );
        document.getRoot().set( "_patchTrustPublicKeyXHex" ).setString( policyCase._pKeyXHex );
        document.getRoot().set( "_patchTrustPublicKeyYHex" ).setString( policyCase._pKeyYHex );
        const expected<string> text = document.dump();
        SW_REQUIRE_TRUE( text.has_value() );
        EngineConfig config;
        if ( policyCase._pExpectedID == nullptr )
        {
            SW_EXPECT_TRUE_MSG( ConfigReader::readConfigJSON( config, *text, "patch policy" ), policyCase._pPolicy );
            SW_EXPECT_TRUE( config._patchSignaturePolicy == PatchSignaturePolicy::Signed );
            continue;
        }
        SW_EXPECT_LOG( policyCase._pExpectedID );
        SW_EXPECT_FALSE_MSG( ConfigReader::readConfigJSON( config, *text, "patch policy" ), policyCase._pPolicy );
    }
}

/** @brief [ConfigManagerTest] 읽는 곳이 없던 창 클리어 색 칸(`_window._clearColor`)은 모르는 키로 거절된다 — 값을 바꿔도 아무 일이 없는 칸을 두지 않는다 */
SW_TEST_CASE( ConfigManagerTest, WindowClearColorIsNotAKey )
{
    JSONDocument document;
    SW_REQUIRE_TRUE( openEngineConfigDocument( document ) );
    document.getRoot().get( "_window" ).set( "_clearColor" ).setString( "0 0 0 1" );
    const expected<string> text = document.dump();
    SW_REQUIRE_TRUE( text.has_value() );
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    EngineConfig config;
    SW_EXPECT_FALSE( ConfigReader::readConfigJSON( config, *text, "clear color" ) );
}

/**
 * @brief [ConfigManagerTest] 대소문자만 다른 키는 그 칸으로 읽고 고칠 철자를 경고한다(키는 대소문자를 무시한다)
 * @details `set` 은 있던 키(`_maxFrameDeltaTime`)를 넘긴 철자로 바꿔 적으므로 파일에는 `_MaxFrameDeltaTime` 하나만 남는다.
 *          경고는 `set` 이 바꾸는 옛 철자에서도 나므로 기대 로그를 `set` 앞에 둔다.
 */
SW_TEST_CASE( ConfigManagerTest, CaseVariantKeyReadsTheFieldWithWarning )
{
    SW_EXPECT_LOG( "Serialization.NameCaseMismatch" );
    JSONDocument document;
    SW_REQUIRE_TRUE( openEngineConfigDocument( document ) );
    document.getRoot().set( "_MaxFrameDeltaTime" ).setFloat( 0.2 );
    const expected<string> text = document.dump();
    SW_REQUIRE_TRUE( text.has_value() );
    SW_EXPECT_TRUE( text->find( "\"_MaxFrameDeltaTime\"" ) != string::npos );
    SW_EXPECT_TRUE( text->find( "\"_maxFrameDeltaTime\"" ) == string::npos );

    ConfigSubsystem manager;
    SW_REQUIRE_TRUE( ConfigSubsystemTestAccess::loadConfigText<EngineConfig>( manager, *text ) );
    SW_REQUIRE_NOT_NULL( manager.getConfig<EngineConfig>() );
    SW_EXPECT_NEAR( 0.2, manager.getConfig<EngineConfig>()->_maxFrameDeltaTime, 1e-6 );
}

/**
 * @brief [ConfigManagerTest] 맞는 파일은 그대로 읽힌다 — 엄격하게 바꿔도 정상 파일 · 구조체 칸 · enum 칸이 실패하지 않는다(엄격 검사의 짝)
 */
SW_TEST_CASE( ConfigManagerTest, ValidFileWithNestedStructLoads )
{
    ConfigSubsystem manager;
    JSONDocument    document;
    SW_REQUIRE_TRUE( document.parse( makeEngineConfigJSON( 800, 600 ) ) );
    document.getRoot().get( "_window" ).set( "_defaultRHI" ).setString( "Vulkan" );
    document.getRoot().set( "_fixedDeltaTime" ).setFloat( 0.02 );
    const expected<string> text = document.dump();
    SW_REQUIRE_TRUE( text.has_value() );
    SW_REQUIRE_TRUE( ConfigSubsystemTestAccess::loadConfigText<EngineConfig>( manager, *text ) );
    SW_REQUIRE_NOT_NULL( manager.getConfig<EngineConfig>() );
    SW_EXPECT_EQUAL( 800u, manager.getConfig<EngineConfig>()->_window._width );
    SW_EXPECT_TRUE( manager.getConfig<EngineConfig>()->_window._defaultRHI == RHIBackend::Vulkan );
}

/**
 * @brief [ConfigManagerTest] 플랫폼 덮어쓰기 합치기 — 둘 다 객체인 칸은 키마다 안으로, 값 · 배열은 덮어쓰기가 통째로 이기고, 객체가 아닌 덮어쓰기는 오류다
 */
SW_TEST_CASE( ConfigManagerTest, PlatformOverrideMergesObjectsAndReplacesValues )
{
    string merged;
    SW_REQUIRE_TRUE( PlatformConfigOverride::apply( R"({"_a":1,"_list":[1,2],"_window":{"_width":800,"_height":600}})",
                                                    R"({"_list":[3],"_window":{"_width":1280},"_new":true})", "test override", merged ) );
    JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( merged ) );
    const JSONValue root = document.getRoot();
    SW_EXPECT_EQUAL( 1, root.get( "_a" ).read<int32>().value_or( 0 ) );
    SW_EXPECT_EQUAL( size_t( 1 ), root.get( "_list" ).size() ); // 배열은 원소 단위로 섞지 않는다
    SW_EXPECT_EQUAL( 1280, root.get( "_window" ).get( "_width" ).read<int32>().value_or( 0 ) );
    SW_EXPECT_EQUAL( 600, root.get( "_window" ).get( "_height" ).read<int32>().value_or( 0 ) ); // 객체 칸은 덮은 키만 바뀐다
    SW_EXPECT_TRUE( root.get( "_new" ).isValid() );                                             // 모르는 키는 옮긴다 — 엄격 읽기가 이름으로 알린다

    SW_EXPECT_LOG( "Config.OverrideNotObject" );
    SW_EXPECT_FALSE( PlatformConfigOverride::apply( R"({"_a":1})", "[1]", "test override", merged ) );
    SW_EXPECT_TRUE( PlatformConfigOverride::makeEngineConfigPath( "Android" ) == PathUtil::joinPath( PathUtil::joinPath( config::kDirRuntimePlatformConfig, "Android" ), "EngineConfig.json" ) );
}

/**
 * @brief [ConfigManagerTest] `_base` 는 적은 파일의 폴더 기준 경로이고 사슬로 이어진다. 객체 칸은 키마다 자식이 이기고, 순환 · 없는 바탕은 오류다
 * @details 바탕 이름은 파일 이름뿐이다. 프로젝트 루트 기준으로 풀면 루트의 `BaseRoot.json` 을 찾다 진다.
 */
SW_TEST_CASE( ConfigManagerTest, BaseChainIsRelativeToTheFileAndRejectsCycles )
{
    const AbsolutePath childPath = test::TestRunner::makeScratchPath( "BaseChild.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( test::TestRunner::makeScratchPath( "BaseRoot.json" ), R"({ "_a": 1, "_b": 1, "_object": { "_x": 1, "_y": 1 } })" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( test::TestRunner::makeScratchPath( "BaseMiddle.json" ), R"({ "_base": "BaseRoot.json", "_b": 2, "_object": { "_y": 2 } })" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( childPath, R"({ "_base": "BaseMiddle.json", "_object": { "_x": 3 } })" ).has_value() );

    string merged;
    SW_REQUIRE_TRUE( ConfigReader::readConfigText( childPath, merged ) == ReadResult::Read );
    JSONDocument document;
    SW_REQUIRE_TRUE( document.parse( merged ) );
    const JSONValue root = document.getRoot();
    SW_EXPECT_FALSE( root.get( "_base" ).isValid() ); // 결과에 남기지 않는다
    SW_EXPECT_EQUAL( 1, root.get( "_a" ).read<int32>().value_or( 0 ) );
    SW_EXPECT_EQUAL( 2, root.get( "_b" ).read<int32>().value_or( 0 ) );
    SW_EXPECT_EQUAL( 3, root.get( "_object" ).get( "_x" ).read<int32>().value_or( 0 ) );
    SW_EXPECT_EQUAL( 2, root.get( "_object" ).get( "_y" ).read<int32>().value_or( 0 ) );

    const AbsolutePath cyclePath = test::TestRunner::makeScratchPath( "BaseCycleA.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( cyclePath, R"({ "_base": "BaseCycleB.json" })" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( test::TestRunner::makeScratchPath( "BaseCycleB.json" ), R"({ "_base": "BaseCycleA.json" })" ).has_value() );
    SW_EXPECT_LOG( "Config.BaseCycle" );
    SW_EXPECT_TRUE( ConfigReader::readConfigText( cyclePath, merged ) == ReadResult::Invalid );

    const AbsolutePath orphanPath = test::TestRunner::makeScratchPath( "BaseOrphan.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( orphanPath, R"({ "_base": "BaseNoSuchFile.json" })" ).has_value() );
    SW_EXPECT_LOG( "Config.BaseMissing" );
    SW_EXPECT_TRUE( ConfigReader::readConfigText( orphanPath, merged ) == ReadResult::Invalid );
}

/**
 * @brief [ConfigManagerTest] 디스크 설정에 덮어쓰기 파일이 바탕 위에 선다 — 없으면 바탕만, 덮어쓰기의 모르는 키는 오류, 덮어쓰기 파일이 바뀌어도 제자리에서 다시 읽는다
 * @details 언리얼 플랫폼 ini 층(`Config/<Platform>/<Platform>Engine.ini`)과 같은 자리. 엔진 기동은 `PlatformConfigOverride::makeEngineConfigPath( build::kPlatformName )` 를 넘긴다.
 */
SW_TEST_CASE( ConfigManagerTest, PlatformOverrideFileLayersOnTheBase )
{
    const AbsolutePath basePath     = test::TestRunner::makeScratchPath( "LayeredEngineConfig.json" );
    const AbsolutePath overridePath = test::TestRunner::makeScratchPath( "LayeredEngineConfig.Platform.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( basePath, makeEngineConfigJSON( 800, 600 ) ).has_value() );

    // 1) 덮어쓰기 파일이 없으면 바탕만 읽는다(선택 층).
    {
        ConfigSubsystem manager;
        SW_REQUIRE_TRUE( manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( basePath.str(), overridePath.str() ) ) != nullptr );
        SW_EXPECT_EQUAL( 800u, manager.getConfig<EngineConfig>()->_window._width );
    }

    // 2) 덮어쓰기는 적은 키만 바꾸고, 덮어쓰기 파일이 바뀌면 다시 읽는다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( overridePath, R"({ "_window": { "_width": 1280 } })" ).has_value() );
    {
        ConfigSubsystem manager;
        SW_REQUIRE_TRUE( manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( basePath.str(), overridePath.str() ) ) != nullptr );
        const EngineConfig* pConfig = manager.getConfig<EngineConfig>();
        SW_EXPECT_EQUAL( 1280u, pConfig->_window._width );
        SW_EXPECT_EQUAL( 600u, pConfig->_window._height );

        SW_REQUIRE_TRUE( FileUtil::writeFile( overridePath, R"({ "_window": { "_width": 1920 }, "_render": { "_shadowLocalCullSlotLimit": 9 } })" ).has_value() );
        SW_EXPECT_LOG( "Config.ReloadNeedsRestart" ); // 창 크기는 `_render` 밖이라 다시 시작해야 반영된다
        SW_EXPECT_TRUE( manager.reloadConfigFile( overridePath.str() ) == ReloadResult::Reloaded );
        SW_EXPECT_TRUE( manager.getConfig<EngineConfig>() == pConfig );
        SW_EXPECT_EQUAL( 9u, pConfig->_render._shadowLocalCullSlotLimit );
        SW_EXPECT_EQUAL( 1280u, pConfig->_window._width );
    }

    // 3) 구운 바탕에는 구운 덮어쓰기 글이 같은 규칙으로 선다(정적 구성의 길).
    {
        ConfigSubsystem manager;
        const string    baked  = makeEngineConfigJSON( 640, 480 );
        EngineConfig*   pBaked = manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromBaked( baked.c_str(), R"({ "_window": { "_height": 360 } })" ) );
        SW_REQUIRE_NOT_NULL( pBaked );
        SW_EXPECT_EQUAL( 640u, pBaked->_window._width );
        SW_EXPECT_EQUAL( 360u, pBaked->_window._height );
    }

    // 4) 덮어쓰기의 모르는 키는 바탕과 같은 엄격 읽기에서 진다 — 기본값으로 떨어지지 않는다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( overridePath, R"({ "_windw": { "_width": 1280 } })" ).has_value() );
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    {
        ConfigSubsystem manager;
        SW_EXPECT_NULL( manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( basePath.str(), overridePath.str() ) ) );
    }

    // 5) 구조체 칸 안의 모르는 키도 모르는 키 하나로 끝난다 — 읽지 못한 `_render` 를 읽기 전 값(새 객체의 0, 범위 밖)으로 되돌리는 길이 범위 검사로 덧나지 않는다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( overridePath, R"({ "_render": { "_shadowCullSlots": 4 } })" ).has_value() );
    {
        ConfigSubsystem manager;
        SW_EXPECT_NULL( manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( basePath.str(), overridePath.str() ) ) );
    }
}

/**
 * @brief [ConfigManagerTest] 품질 단계는 바탕 → 플랫폼 → 단계 순으로 선다 — 단계가 이기고, 단계가 적지 않은 키는 플랫폼 값이 남고, 단계 없음은 바탕(+ 플랫폼) 그대로다
 * @details 언리얼 스케일러빌리티 그룹 · 유니티 SRP 품질 에셋 자리. 단계 표가 바뀌어도 제자리에서 다시 읽는다.
 *          프로젝트 설정 창이 받는 경로(`collectFileSources`)는 바탕 파일 하나다 — 창은 그 파일 글을 열고 쓰므로 합친 값(플랫폼 · 단계)이 바탕 파일로 새지 않는다.
 */
SW_TEST_CASE( ConfigManagerTest, RenderQualityTierLayersAfterPlatform )
{
    const AbsolutePath basePath     = test::TestRunner::makeScratchPath( "QualityEngineConfig.json" );
    const AbsolutePath overridePath = test::TestRunner::makeScratchPath( "QualityEngineConfig.Platform.json" );
    const AbsolutePath qualityPath  = test::TestRunner::makeScratchPath( "QualityRenderQuality.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( basePath, makeEngineConfigJSON( 800, 600 ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( overridePath, R"({ "_window": { "_width": 1280 }, "_render": { "_shadowLocalCullSlotLimit": 10, "_maxExtraViewCount": 5 } })" ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( qualityPath, R"({ "low": { "_shadowLocalCullSlotLimit": 4, "_textureStreaming": { "_poolMegabytes": 256 } }, "high": {} })" ).has_value() );

    ConfigSubsystem baseOnly;
    SW_REQUIRE_TRUE( ConfigSubsystemTestAccess::loadConfig<EngineConfig>( baseOnly, basePath.str() ) );
    const RenderSettings& baseRender = baseOnly.getConfig<EngineConfig>()->_render;

    // 1) 단계가 플랫폼 위에 선다 — 같은 키는 단계가, 단계가 적지 않은 키는 플랫폼이, 둘 다 적지 않은 키는 바탕이 남는다.
    {
        ConfigSubsystem     manager;
        const EngineConfig* pConfig = manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( basePath.str(), overridePath.str() ).withRenderQuality( qualityPath.str(), "low" ) );
        SW_REQUIRE_NOT_NULL( pConfig );
        SW_EXPECT_EQUAL( 4u, pConfig->_render._shadowLocalCullSlotLimit );
        SW_EXPECT_EQUAL( 5u, pConfig->_render._maxExtraViewCount );
        SW_EXPECT_EQUAL( 256u, pConfig->_render._textureStreaming._poolMegabytes );
        SW_EXPECT_EQUAL( baseRender._textureStreaming._uploadsPerFrame, pConfig->_render._textureStreaming._uploadsPerFrame ); // 구조체 칸도 적은 키만 바뀐다
        SW_EXPECT_EQUAL( 1280u, pConfig->_window._width );

        // 프로젝트 설정 창은 바탕 파일만 받는다(합친 값을 쓸 자리가 없다).
        const vector<ConfigSubsystem::FileSource> listSource = manager.collectFileSources();
        SW_REQUIRE_EQUAL( size_t( 1 ), listSource.size() );
        SW_EXPECT_TRUE( listSource[0]._typeName == EngineConfig::StaticType()->_name );
        SW_EXPECT_TRUE( listSource[0]._path.isSamePath( basePath ) );

        // 2) 단계 표가 바뀌면 제자리에서 다시 읽는다.
        SW_REQUIRE_TRUE( FileUtil::writeFile( qualityPath, R"({ "low": { "_shadowLocalCullSlotLimit": 2 }, "high": {} })" ).has_value() );
        SW_EXPECT_TRUE( manager.reloadConfigFile( qualityPath.str() ) == ReloadResult::Reloaded );
        SW_EXPECT_TRUE( manager.getConfig<EngineConfig>() == pConfig );
        SW_EXPECT_EQUAL( 2u, pConfig->_render._shadowLocalCullSlotLimit );
    }

    // 3) 단계 없음(빈 이름)과 빈 단계(high)는 아래 층 그대로다.
    for ( const utf8* pTier : { "", "high" } )
    {
        ConfigSubsystem     manager;
        const EngineConfig* pConfig = manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( basePath.str(), overridePath.str() ).withRenderQuality( qualityPath.str(), pTier ) );
        SW_REQUIRE_NOT_NULL( pConfig );
        SW_EXPECT_EQUAL( 10u, pConfig->_render._shadowLocalCullSlotLimit );
    }
    {
        ConfigSubsystem     manager;
        const EngineConfig* pConfig = manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( basePath.str() ).withRenderQuality( qualityPath.str(), "" ) );
        SW_REQUIRE_NOT_NULL( pConfig );
        SW_EXPECT_EQUAL( baseRender._shadowLocalCullSlotLimit, pConfig->_render._shadowLocalCullSlotLimit );
        SW_EXPECT_EQUAL( baseRender._maxExtraViewCount, pConfig->_render._maxExtraViewCount );
    }

    // 4) 구운 출처도 같은 순서로 선다(정적 구성의 길).
    {
        ConfigSubsystem     manager;
        const string        baked   = makeEngineConfigJSON( 640, 480 );
        const EngineConfig* pConfig = manager.loadHostConfig<EngineConfig>(
            ConfigSource::makeFromBaked( baked.c_str(), R"({ "_render": { "_shadowLocalCullSlotLimit": 10, "_maxExtraViewCount": 5 } })" )
                .withRenderQuality( R"({ "low": { "_shadowLocalCullSlotLimit": 4 } })", "low" ) );
        SW_REQUIRE_NOT_NULL( pConfig );
        SW_EXPECT_EQUAL( 4u, pConfig->_render._shadowLocalCullSlotLimit );
        SW_EXPECT_EQUAL( 5u, pConfig->_render._maxExtraViewCount );
    }
}

/**
 * @brief [ConfigManagerTest] 없는 단계 이름 · 단계의 모르는 키 · `_render` 밖 칸 · 단계를 골랐는데 표가 없는 것은 모두 로드 오류다(바탕으로 떨어지지 않는다)
 */
SW_TEST_CASE( ConfigManagerTest, RenderQualityRejectsUnknownTierAndKey )
{
    const AbsolutePath basePath    = test::TestRunner::makeScratchPath( "QualityRejectEngineConfig.json" );
    const AbsolutePath qualityPath = test::TestRunner::makeScratchPath( "QualityRejectRenderQuality.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( basePath, makeEngineConfigJSON( 800, 600 ) ).has_value() );

    // 1) 표가 없다.
    SW_EXPECT_LOG( "Config.RenderQualityMissing" );
    {
        ConfigSubsystem manager;
        SW_EXPECT_NULL( manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( basePath.str() ).withRenderQuality( qualityPath.str(), "low" ) ) );
    }

    // 2) 없는 단계 이름.
    SW_REQUIRE_TRUE( FileUtil::writeFile( qualityPath, R"({ "low": {}, "high": {} })" ).has_value() );
    SW_EXPECT_LOG( "Config.RenderQualityUnknownTier" );
    {
        ConfigSubsystem manager;
        SW_EXPECT_NULL( manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( basePath.str() ).withRenderQuality( qualityPath.str(), "nope" ) ) );
    }

    // 3) 단계의 모르는 키, 그리고 `_render` 밖 칸(단계는 `_render` 안쪽이라 `_window` 는 RenderSettings 의 모르는 키다).
    SW_EXPECT_LOG( "Serialization.OrphanValue" );
    for ( const utf8* pTiers : { R"({ "low": { "_shadowCullSlots": 4 } })", R"({ "low": { "_window": { "_width": 1 } } })" } )
    {
        SW_REQUIRE_TRUE( FileUtil::writeFile( qualityPath, pTiers ).has_value() );
        ConfigSubsystem manager;
        SW_EXPECT_NULL( manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( basePath.str() ).withRenderQuality( qualityPath.str(), "low" ) ) );
    }

    // 4) 단계가 객체가 아니다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( qualityPath, R"({ "low": 1 })" ).has_value() );
    SW_EXPECT_LOG( "Config.RenderQualityTierNotObject" );
    {
        ConfigSubsystem manager;
        SW_EXPECT_NULL( manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( basePath.str() ).withRenderQuality( qualityPath.str(), "low" ) ) );
    }
}

/**
 * @brief [ConfigManagerTest] 커밋된 단계 표(구성 때 구운 사본)의 단계마다 커밋된 엔진 설정 위에 읽히고, 기본 단계 high(`gv_renderQuality`)는 바탕 값 그대로다
 * @details high 가 바탕을 바꾸면 기본 실행의 렌더 값이 바뀌어 골든이 흔들린다 — 바탕이 곧 high 다.
 */
SW_TEST_CASE( ConfigManagerTest, CommittedRenderQualityTiersLoad )
{
    JSONDocument tiers;
    SW_REQUIRE_TRUE( tiers.parse( shipping_host::kRenderQualityJSON, "RenderQuality.json (configure-time copy)" ) );
    const vector<string> listTier = tiers.getRoot().getMemberNames();
    SW_EXPECT_TRUE( listTier.empty() == false );

    ConfigSubsystem baseOnly;
    SW_REQUIRE_NOT_NULL( baseOnly.loadHostConfig<EngineConfig>( ConfigSource::makeFromBaked( shipping_host::kEngineConfigJSON ) ) );
    const expected<string> baseText = JSONSerializer::serialize( baseOnly.getConfig<EngineConfig>(), *EngineConfig::StaticType() );
    SW_REQUIRE_TRUE( baseText.has_value() );

    bool bHasHigh = false;
    for ( const string& tier : listTier )
    {
        ConfigSubsystem     manager;
        const EngineConfig* pConfig = manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromBaked( shipping_host::kEngineConfigJSON ).withRenderQuality( shipping_host::kRenderQualityJSON, tier ) );
        SW_REQUIRE_TRUE_MSG( pConfig != nullptr, tier.c_str() );
        if ( tier != "high" )
            continue;
        bHasHigh                        = true;
        const expected<string> highText = JSONSerializer::serialize( pConfig, *EngineConfig::StaticType() );
        SW_REQUIRE_TRUE( highText.has_value() );
        SW_EXPECT_TRUE( *highText == *baseText );
    }
    SW_EXPECT_TRUE( bHasHigh );
}

/**
 * @brief [ConfigManagerTest] 커밋된 설정의 머티리얼 품질 상한 — 데스크톱 High, Android 플랫폼 층 Medium, 품질 단계 low 는 Low · medium 은 Medium(플랫폼 위에 선다)
 * @details 언리얼 장치 프로필 · 스케일러빌리티의 r.MaterialQualityLevel 자리다(모바일 하한은 Low · Medium). 렌더러가 이 값을 머티리얼 캐시에 넣는다(`MaterialCache::setQualityCap`).
 *          셰이더 LOD 상한(`_maxShaderLOD`)은 바탕 600 이고 지금 어느 층도 낮추지 않는다(에셋 값 300 을 그대로 쓴다 — 셰이더가 `SHADER_LOD` 를 읽지 않아 낮춰도 그림이 같다).
 */
SW_TEST_CASE( ConfigManagerTest, CommittedMaterialQualityPerPlatformAndTier )
{
    const string androidPath = PlatformConfigOverride::makeEngineConfigPath( "Android" );
    const struct
    {
        const utf8*          _pOverridePath;
        const utf8*          _pTier;
        MaterialQualityLevel _expected;
    } kArrCase[] = {
        {                 "",       "",   MaterialQualityLevel::High},
        {                 "",   "high",   MaterialQualityLevel::High},
        {                 "", "medium", MaterialQualityLevel::Medium},
        {                 "",    "low",    MaterialQualityLevel::Low},
        {androidPath.c_str(),       "", MaterialQualityLevel::Medium},
        {androidPath.c_str(),  "ultra", MaterialQualityLevel::Medium},
        {androidPath.c_str(),    "low",    MaterialQualityLevel::Low},
    };
    for ( const auto& testCase : kArrCase )
    {
        ConfigSubsystem     manager;
        const EngineConfig* pConfig =
            manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( config::kFileRuntimeEngineConfig, testCase._pOverridePath ).withRenderQuality( config::kFileRuntimeRenderQuality, testCase._pTier ) );
        SW_REQUIRE_TRUE_MSG( pConfig != nullptr, testCase._pTier );
        SW_EXPECT_TRUE_MSG( pConfig->_render._materialQualityLevel == testCase._expected, testCase._pTier );
        SW_EXPECT_TRUE_MSG( pConfig->_render._maxShaderLOD == 600u, testCase._pTier );
    }
}

/**
 * @brief [ConfigManagerTest] 단계를 바꾸면 엔진 설정을 제자리에서 다시 읽고 알린다 — 없는 단계는 이전 값 · 이전 단계를 두고, 파일 다시 읽기는 새 단계로 합친다
 * @details 사용자 옵션 `graphics.renderQuality` → `gv_renderQuality` → `applyRenderQuality` 의 끝(언리얼 ScalabilityQuality 즉시 적용).
 */
SW_TEST_CASE( ConfigManagerTest, RenderQualityAppliesInPlace )
{
    const AbsolutePath basePath    = test::TestRunner::makeScratchPath( "QualityApplyEngineConfig.json" );
    const AbsolutePath qualityPath = test::TestRunner::makeScratchPath( "QualityApplyRenderQuality.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( basePath, makeEngineConfigJSON( 800, 600 ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( qualityPath, R"({ "low": { "_shadowLocalCullSlotLimit": 4 }, "high": {} })" ).has_value() );

    ConfigSubsystem manager;
    SW_EXPECT_LOG( "ConfigSubsystem.RenderQualityBeforeLoad" );
    SW_EXPECT_FALSE( ConfigSubsystemTestAccess::applyRenderQuality( manager, "low" ) ); // 읽은 출처가 없으면 다시 읽을 수 없다

    const EngineConfig* pConfig = manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( basePath.str() ).withRenderQuality( qualityPath.str(), "high" ) );
    SW_REQUIRE_NOT_NULL( pConfig );
    const uint32       baseLimit          = pConfig->_render._shadowLocalCullSlotLimit;
    uint32             notifyCount        = 0;
    const Subscription reloadSubscription = manager.onConfigReloaded().add( SW_DELEGATE_LAMBDA( Delegate<void( const hashed_string& )>, [&notifyCount]( const hashed_string& )
    {
        ++notifyCount;
    } ) );

    // 1) 단계를 바꾸면 같은 객체에 새 값이 들고 한 번 알린다. 같은 단계는 다시 읽지 않는다.
    SW_EXPECT_TRUE( ConfigSubsystemTestAccess::applyRenderQuality( manager, "low" ) );
    SW_EXPECT_TRUE( manager.getConfig<EngineConfig>() == pConfig );
    SW_EXPECT_EQUAL( 4u, pConfig->_render._shadowLocalCullSlotLimit );
    SW_EXPECT_TRUE( ConfigSubsystemTestAccess::applyRenderQuality( manager, "low" ) );
    SW_EXPECT_EQUAL( 1u, notifyCount );

    // 2) 없는 단계는 오류이고 값과 단계는 그대로다.
    SW_EXPECT_LOG( "Config.RenderQualityUnknownTier" );
    SW_EXPECT_FALSE( ConfigSubsystemTestAccess::applyRenderQuality( manager, "nope" ) );
    SW_EXPECT_EQUAL( 4u, pConfig->_render._shadowLocalCullSlotLimit );
    SW_EXPECT_EQUAL( 1u, notifyCount );

    // 3) 바탕 파일을 다시 읽어도 고른 단계(low)가 위에 선다. 창 크기는 `_render` 밖이라 그대로다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( basePath, makeEngineConfigJSON( 1024, 600 ) ).has_value() );
    SW_EXPECT_LOG( "Config.ReloadNeedsRestart" );
    SW_EXPECT_TRUE( manager.reloadConfigFile( basePath.str() ) == ReloadResult::Reloaded );
    SW_EXPECT_EQUAL( 800u, pConfig->_window._width );
    SW_EXPECT_EQUAL( 4u, pConfig->_render._shadowLocalCullSlotLimit );

    // 4) 기본 단계로 돌아가면 바탕 값이다.
    SW_EXPECT_TRUE( ConfigSubsystemTestAccess::applyRenderQuality( manager, "high" ) );
    SW_EXPECT_EQUAL( baseLimit, pConfig->_render._shadowLocalCullSlotLimit );
}

/**
 * @brief [ConfigManagerTest] 이미 읽은 엔진 설정을 덮는 길(품질 단계 바꾸기 · 파일 다시 읽기)은 울타리(엔진 렌더러의 "받은 패킷을 모두 끝낸다")를 지난 뒤에만 새 값이 보인다
 * @details 울타리 안에서 본 값은 옛 값이다 — 렌더 스레드가 앞 패킷을 끝내기 전에는 새 값이 쓰이지 않는다. 첫 읽기와 읽지 못한 다시 읽기는 덮지 않으므로 울타리를 부르지 않는다.
 */
SW_TEST_CASE( ConfigManagerTest, InPlaceWriteWaitsForWriteFence )
{
    const AbsolutePath basePath    = test::TestRunner::makeScratchPath( "FenceEngineConfig.json" );
    const AbsolutePath qualityPath = test::TestRunner::makeScratchPath( "FenceRenderQuality.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( basePath, makeEngineConfigJSON( 800, 600 ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( qualityPath, R"({ "low": { "_shadowLocalCullSlotLimit": 4 }, "high": {} })" ).has_value() );

    ConfigSubsystem manager;
    uint32          fenceCount   = 0;
    uint32          limitAtFence = 0;
    uint32          widthAtFence = 0;
    manager.setWriteFence( SW_DELEGATE_LAMBDA( ConfigWriteFenceDelegate, [&]()
    {
        ++fenceCount;
        const EngineConfig* pSeen = manager.getConfig<EngineConfig>();
        limitAtFence              = pSeen != nullptr ? pSeen->_render._shadowLocalCullSlotLimit : 0u;
        widthAtFence              = pSeen != nullptr ? pSeen->_window._width : 0u;
    } ) );

    // 1) 첫 읽기는 덮지 않는다.
    const EngineConfig* pConfig = manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( basePath.str() ).withRenderQuality( qualityPath.str(), "high" ) );
    SW_REQUIRE_NOT_NULL( pConfig );
    SW_EXPECT_EQUAL( 0u, fenceCount );
    const uint32 baseLimit = pConfig->_render._shadowLocalCullSlotLimit;

    // 2) 단계 바꾸기 — 울타리 안에서는 옛 값, 지난 뒤에는 새 값.
    SW_EXPECT_TRUE( ConfigSubsystemTestAccess::applyRenderQuality( manager, "low" ) );
    SW_EXPECT_EQUAL( 1u, fenceCount );
    SW_EXPECT_EQUAL( baseLimit, limitAtFence );
    SW_EXPECT_EQUAL( 4u, pConfig->_render._shadowLocalCullSlotLimit );

    // 3) 읽지 못하면 덮지 않으므로 기다리지도 않는다.
    SW_EXPECT_LOG( "Config.RenderQualityUnknownTier" );
    SW_EXPECT_FALSE( ConfigSubsystemTestAccess::applyRenderQuality( manager, "nope" ) );
    SW_EXPECT_EQUAL( 1u, fenceCount );

    // 4) 파일 다시 읽기도 같은 울타리를 지난다. 단계 low 가 위에 서므로 값은 그대로고, 울타리 안에서 보이는 것도 같은 값이다.
    SW_REQUIRE_TRUE( FileUtil::writeFile( basePath, makeEngineConfigJSON( 800, 600 ) ).has_value() );
    SW_EXPECT_TRUE( manager.reloadConfigFile( basePath.str() ) == ReloadResult::Reloaded );
    SW_EXPECT_EQUAL( 2u, fenceCount );
    SW_EXPECT_EQUAL( 800u, widthAtFence );
    SW_EXPECT_EQUAL( 4u, limitAtFence );
    manager.setWriteFence( {} );
}

/**
 * @brief [ConfigManagerTest] 품질 단계 바꾸기는 `_render` 만 덮는다 — 디스크에서 바뀐 다른 칸(창 크기)은 다시 읽기 전까지 그대로다
 * @details 다른 칸(맵 · 목록 · 문자열)은 워커 · 에셋 로더가 울타리 없이 읽는다. 엔진 설정 전체를 덮으면 그 읽기가 해제된 저장소를 본다.
 */
SW_TEST_CASE( ConfigManagerTest, RenderQualityRewritesOnlyRenderSettings )
{
    const AbsolutePath basePath    = test::TestRunner::makeScratchPath( "QualityOnlyRenderEngineConfig.json" );
    const AbsolutePath qualityPath = test::TestRunner::makeScratchPath( "QualityOnlyRenderQuality.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( basePath, makeEngineConfigJSON( 800, 600 ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( qualityPath, R"({ "low": { "_shadowLocalCullSlotLimit": 4 }, "high": {} })" ).has_value() );

    ConfigSubsystem     manager;
    const EngineConfig* pConfig = manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( basePath.str() ).withRenderQuality( qualityPath.str(), "high" ) );
    SW_REQUIRE_NOT_NULL( pConfig );
    SW_REQUIRE_TRUE( FileUtil::writeFile( basePath, makeEngineConfigJSON( 1024, 600 ) ).has_value() );

    SW_EXPECT_TRUE( ConfigSubsystemTestAccess::applyRenderQuality( manager, "low" ) );
    SW_EXPECT_EQUAL( 4u, pConfig->_render._shadowLocalCullSlotLimit );
    SW_EXPECT_EQUAL( 800u, pConfig->_window._width );
}

/**
 * @brief [ConfigManagerTest] 읽은 설정을 설정 서브시스템을 만든 스레드 밖에서 덮으려 하면 Release 에서도 거절하고 값은 그대로다
 * @details 울타리는 렌더 스레드만 기다린다. 다른 스레드(콘솔 입력 · 워커)가 `gv_renderQuality` 를 바꿔 덮으면 게임 스레드의 읽기와 겹친다. 변이: 검사를 단언으로 되돌리면 Release 에서 값이 바뀐다.
 */
SW_TEST_CASE( ConfigManagerTest, EngineConfigOverwriteRejectsOtherThread )
{
    const AbsolutePath basePath    = test::TestRunner::makeScratchPath( "WrongThreadEngineConfig.json" );
    const AbsolutePath qualityPath = test::TestRunner::makeScratchPath( "WrongThreadRenderQuality.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( basePath, makeEngineConfigJSON( 800, 600 ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( qualityPath, R"({ "low": { "_shadowLocalCullSlotLimit": 4 }, "high": {} })" ).has_value() );

    ConfigSubsystem     manager;
    const EngineConfig* pConfig = manager.loadHostConfig<EngineConfig>( ConfigSource::makeFromDisk( basePath.str() ).withRenderQuality( qualityPath.str(), "high" ) );
    SW_REQUIRE_NOT_NULL( pConfig );
    const uint32 baseLimit = pConfig->_render._shadowLocalCullSlotLimit;

    SW_EXPECT_LOG( "Config.OverwriteWrongThread" );
    bool       bApplied = true;
    sw::thread worker( sw::ThreadTestAccess::getKey(), "TestWorker", [&manager, &bApplied]()
    {
        bApplied = ConfigSubsystemTestAccess::applyRenderQuality( manager, "low" );
    } );
    worker.join();
    SW_EXPECT_FALSE( bApplied );
    SW_EXPECT_EQUAL( baseLimit, pConfig->_render._shadowLocalCullSlotLimit );

    // 같은 스레드는 그대로 덮는다(단계가 바뀌지 않았으므로 다시 고를 수 있다).
    SW_EXPECT_TRUE( ConfigSubsystemTestAccess::applyRenderQuality( manager, "low" ) );
    SW_EXPECT_EQUAL( 4u, pConfig->_render._shadowLocalCullSlotLimit );
}

/** @brief [ConfigManagerTest] `readConfig` 길도 `_base` 사슬을 합친다 — 같은 파일이 `readConfigFile` 과 같은 값이 된다 */
SW_TEST_CASE( ConfigManagerTest, ReadConfigMergesBaseChain )
{
    const AbsolutePath childPath = test::TestRunner::makeScratchPath( "ReadConfigBaseChild.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( test::TestRunner::makeScratchPath( "ReadConfigBaseRoot.json" ), makeEngineConfigJSON( 800, 600 ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( childPath, R"({ "_base": "ReadConfigBaseRoot.json", "_window": { "_width": 1024 } })" ).has_value() );

    const expected<EngineConfig> config = ConfigReader::readConfig( ConfigFileID<EngineConfig>{ childPath.c_str() } );
    SW_REQUIRE_TRUE( config.has_value() );
    SW_EXPECT_EQUAL( 1024u, config->_window._width );
    SW_EXPECT_EQUAL( 600u, config->_window._height );
}

/** @brief [ConfigManagerTest] 자식 역할: 구운 글 없이 구운 출처를 만든다. 경로 빈 디스크 출처로 바뀌지 않고 멈춰야 한다. */
SW_TEST_CHILD_ROLE( ConfigManagerTest, BakedSourceWithoutJSONChild )
{
    const ConfigSource source = ConfigSource::makeFromBaked( nullptr );
    SW_EXPECT_TRUE( source.isBaked() == false ); // 여기까지 오면 멈추지 않은 것이다
}

/** @brief [ConfigManagerTest] 출처 종류는 만든 함수가 정한다 — 빈 글도 구운 출처이고, 글 없는 구운 출처는 멈춘다 */
SW_TEST_CASE( ConfigManagerTest, BakedSourceTypeDoesNotDependOnThePointer, ._pTags = "slow", ._timeout = Duration::fromSeconds( 180 ) )
{
    SW_EXPECT_TRUE( ConfigSource::makeFromBaked( "" ).isBaked() );
    SW_EXPECT_FALSE( ConfigSource::makeFromDisk( "" ).isBaked() );

    const test::ChildRunResult child = test::ChildRunResult::runChildRole( "ConfigManagerTest.BakedSourceWithoutJSONChild", {}, Duration::fromSeconds( 120 ) );
    SW_EXPECT_TRUE_MSG( child._exitCode.has_value() && *child._exitCode != 0, child.getOutputTail() );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( child._output, "ConfigSource::makeFromBaked got no baked JSON" ), child.getOutputTail() );
}

/** @brief [ConfigManagerTest] 자식 역할: 빈 기동 설정 칸을 읽는다. 배포 구성에서도 널을 돌려주지 않고 멈춰야 한다. */
SW_TEST_CHILD_ROLE( ConfigManagerTest, EmptyEngineSettingsSlotChild )
{
    EngineDefaultSettingsAutoRegister::Target target{ "TestEmptyEngineSettingsSlot" };
    const void* const                         pLoaded = EngineDefaultSettingsAutoRegister::requireLoaded( target, "empty slot probe" );
    SW_EXPECT_TRUE( pLoaded == nullptr ); // 여기까지 오면 멈추지 않은 것이다
}

/** @brief [ConfigManagerTest] 기동 설정 창구 둘(`EngineDefaultSettings` · `EngineStartupSettings`)이 지나는 `requireLoaded` 는 빈 칸에서 멈춘다 */
SW_TEST_CASE( ConfigManagerTest, EngineSettingsReadBeforeLoadStops, ._pTags = "slow", ._timeout = Duration::fromSeconds( 180 ) )
{
    const test::ChildRunResult child = test::ChildRunResult::runChildRole( "ConfigManagerTest.EmptyEngineSettingsSlotChild", {}, Duration::fromSeconds( 120 ) );
    SW_EXPECT_TRUE_MSG( child._exitCode.has_value() && *child._exitCode != 0, child.getOutputTail() );
    SW_EXPECT_TRUE_MSG( StringUtil::contains( child._output, "empty slot probe" ), child.getOutputTail() );
}

SW_TEST_FILE_END()
