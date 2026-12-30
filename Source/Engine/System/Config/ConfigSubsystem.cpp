#include "pch.h"

#include "Engine/System/Config/ConfigSubsystem.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Concurrency/thread.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Data/Serialization/Serializer/ReloadResult.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/System/Config/GameSelection.h"
#include "Engine/System/Config/Serialization/PlatformConfigOverride.h"

#include "sw/config/ConfigConstants.h"
#include "sw/config/ScriptReadMembers/GameConfig.gen.h" // 스크립트가 쓰는 멤버 이름을 바꾸면 여기서 컴파일이 멈춘다
#include "sw/config/ShippingGameDefaults.h"
#include "sw/config/ShippingHostDefaults.h"

#include "Foundation/Reflection/TypeInfo.h"

// 언리얼 스케일러빌리티 그룹(`sg.*`) · 유니티 품질 단계 자리. 기본 단계 high 는 바탕 값 그대로다. 사용자 옵션 `graphics.renderQuality` 가 값을 넣고(명령줄이 이긴다),
// 바뀌면 엔진 설정을 제자리에서 다시 읽는다(`ConfigSubsystem::applyRenderQuality`).
SW_GLOBAL_VARIABLE( sw::GlobalString, gv_renderQuality, "high",
                    "렌더 품질 단계 — Config/Engine/RenderQuality.json 의 단계 이름 low · medium · high · ultra (사용자 설정 graphics.renderQuality, 엔진 설정 _render 위에 합친다, 빈 글이면 단계 없음)" );

namespace sw
{
    ConfigSource::ConfigSource( bool bBaked )
        : _bBaked{ bBaked ? SW_TRUE : SW_FALSE }
        , _base{}
        , _override{}
        , _qualityTiers{}
        , _qualityTier{}
    {
    }

    ConfigSource ConfigSource::makeFromDisk( string_view path, string_view overridePath )
    {
        ConfigSource source( false );
        source._base = source.makeLayer( path, "" );
        if ( overridePath.empty() == false )
            source._override = source.makeLayer( overridePath, "" );
        return source;
    }

    ConfigSource ConfigSource::makeFromBaked( const utf8* pJSON, const utf8* pOverrideJSON )
    {
        if ( pJSON == nullptr )
            FatalFormat::reportFatalError( "ConfigSource::makeFromBaked got no baked JSON (the generated constant is missing)" );
        ConfigSource source( true );
        source._base = source.makeLayer( pJSON, "baked_config" );
        if ( pOverrideJSON != nullptr )
            source._override = source.makeLayer( pOverrideJSON, "baked_config override" );
        return source;
    }

    ConfigSource ConfigSource::withRenderQuality( string_view tiers, string_view tierName ) const
    {
        ConfigSource source  = withRenderQualityTier( tierName );
        source._qualityTiers = makeLayer( tiers, "baked_config render quality" );
        return source;
    }

    ConfigSource ConfigSource::withRenderQualityTier( string_view tierName ) const
    {
        ConfigSource source = *this;
        source._qualityTier = string( tierName );
        return source;
    }

    ConfigSource::Layer ConfigSource::makeLayer( string_view location, const utf8* pBakedLabel ) const
    {
        Layer layer{};
        if ( isBaked() )
        {
            layer._text  = string( location );
            layer._label = pBakedLabel;
        }
        else
        {
            layer._path  = ConfigReader::resolveConfigPath( location );
            layer._label = layer._path.str();
        }
        return layer;
    }

    bool ConfigSource::usesFile( string_view path ) const
    {
        if ( isBaked() )
            return false;
        return PathUtil::isSameDiskPath( path, _base._path.str() ) || ( _override.has_value() && PathUtil::isSameDiskPath( path, _override->_path.str() ) ) ||
               ( _qualityTier.empty() == false && PathUtil::isSameDiskPath( path, _qualityTiers._path.str() ) );
    }

    ReadResult ConfigSource::readLayer( const Layer& layer, string& outText ) const
    {
        if ( isBaked() == false )
            return FileUtil::readOptionalTextFile( layer._path, outText );
        outText = layer._text;
        return ReadResult::Read;
    }

    bool ConfigSource::readText( const hashed_string& typeName, string& outJSON, string& outLabel ) const
    {
        outLabel              = _base._label;
        const ReadResult read = isBaked() ? readLayer( _base, outJSON ) : ConfigReader::readConfigText( _base._path, outJSON ); // 파일은 맨 위 `_base` 사슬까지 합친다
        if ( read == ReadResult::Missing )
            SW_LOG_ERROR_ID( "Config.RequiredMissing", "Required config %# was not found at '%#'", typeName.c_str(), _base._label.c_str() );
        if ( read != ReadResult::Read )
            return false; // 이유는 읽기 · 바탕 합치기가 오류로 남겼다

        string layerJSON;
        if ( _override.has_value() )
        {
            const ReadResult overrideRead = readLayer( *_override, layerJSON );
            if ( overrideRead == ReadResult::Invalid )
                return false;                       // 이유는 읽기가 오류로 남겼다
            if ( overrideRead == ReadResult::Read ) // 덮어쓰기 파일은 선택이다 — 없으면 바탕만
            {
                const string base = std::move( outJSON );
                if ( PlatformConfigOverride::apply( base, layerJSON, _override->_label.c_str(), outJSON ) == false )
                    return false;
                // 합친 글의 모르는 키 · 범위 밖 값은 어느 층에서 왔는지 모른다 — 출처에 층을 모두 적는다.
                outLabel += " + ";
                outLabel += _override->_label;
            }
        }
        if ( _qualityTier.empty() )
            return true;
        // 단계를 골랐으면 표는 필수다 — 없는 표를 "단계 없음" 으로 읽으면 고른 단계가 조용히 무시된다.
        const ReadResult tiersRead = readLayer( _qualityTiers, layerJSON );
        if ( tiersRead == ReadResult::Missing )
            SW_LOG_ERROR_ID( "Config.RenderQualityMissing", "Render quality tier '%#' was chosen but the tier table %# is missing", _qualityTier.c_str(), _qualityTiers._label.c_str() );
        if ( tiersRead != ReadResult::Read )
            return false;
        StringBuilder<constant::buffer::kMax512> qualityLabel;
        qualityLabel.appendFormat( "%#[%#]", _qualityTiers._label, _qualityTier );
        const string base = std::move( outJSON );
        if ( RenderQualityOverride::apply( base, layerJSON, _qualityTier, qualityLabel.c_str(), outJSON ) == false )
            return false;
        outLabel += " + ";
        outLabel += qualityLabel.view();
        return true;
    }

    // 정적 구성(배포 · 웹 · Android 개발 — 기기에 프로젝트 폴더가 없다)은 디스크의 `Config/` 를 보지 않고 베이크한 JSON(엔진 설정 · 베이크한 게임의 프리셋)만 읽는다.
    // 그래서 배포 실행이 읽는 엔진 쪽 설정은 모두 엔진 설정의 섹션이다(가림 판정 · 자동 렌더 배율 · 송신 조절 · 메모리 예산). 따로 읽는 파일(`ConfigReader::readConfig`)은 개발 도구 몫이다.
    // 구운 글이 역직렬화되지 않으면(정적 링크에서 리플렉션 등록기가 빠졌다) 엄격 읽기가 키 이름과 함께 실패로 드러낸다.
    // 플랫폼 덮어쓰기 층(`PlatformConfigOverride` — 언리얼 플랫폼 ini 자리)이 엔진 설정 위에 선다. 디스크 구성은 이 플랫폼의 파일(없어도 된다), 정적 구성은 구운 글.
    // 그 위에 고른 품질 단계(`RenderQualityOverride`, `gv_renderQuality`)가 선다 — 디스크 구성은 단계 표 파일, 정적 구성은 구운 표.
    template <>
    ConfigSource ConfigSubsystem::makeHostSource<EngineConfig>()
    {
        const string qualityTier = gv_renderQuality.get();
        if constexpr ( build::kStaticModules )
        {
            return ConfigSource::makeFromBaked( shipping_host::kEngineConfigJSON, shipping_host::kEngineConfigPlatformOverrideJSON ).withRenderQuality( shipping_host::kRenderQualityJSON, qualityTier );
        }
        else
        {
            return ConfigSource::makeFromDisk( config::kFileRuntimeEngineConfig, PlatformConfigOverride::makeEngineConfigPath( build::kPlatformName ) )
                .withRenderQuality( config::kFileRuntimeRenderQuality, qualityTier );
        }
    }

    template <>
    ConfigSource ConfigSubsystem::makeHostSource<GameConfig>()
    {
        if constexpr ( build::kStaticModules )
            return ConfigSource::makeFromBaked( shipping_host::kGameConfigJSON );
        else
            return ConfigSource::makeFromDisk( GameSelection::getConfigPath() );
    }

    ConfigSubsystem::ConfigSubsystem()
        : _hostConfigs{}
        , _writeThread{ ThreadUtil::getCurrentThreadNumber() }
        , _onConfigReloaded{}
        , _writeFence{}
    {
        std::apply( []( auto&... host )
        { ( ( host._pValue = make_unique<std::remove_reference_t<decltype( *host._pValue )>>() ), ... ); }, _hostConfigs );
    }

    ConfigSubsystem::~ConfigSubsystem() = default;

    SubsystemInitResult ConfigSubsystem::initializeSubsystem()
    {
        bool bLoaded = true;
        forEachHostConfig( [this, &bLoaded]( auto& value )
        {
            using Config = std::remove_reference_t<decltype( value )>;
            bLoaded      = bLoaded && loadHostConfig<Config>( makeHostSource<Config>() ) != nullptr;
        } );
        if ( bLoaded == false )
            return SubsystemInitResult::Failed;
        // 사용자 설정이 기동 때 저장값을 넣거나 메뉴 · 콘솔이 바꾸면 그 자리에서 다시 읽는다.
        // 실패한 초기화 뒤에는 `shutdownSubsystem` 이 불리지 않으므로 콜백은 마지막에 건다.
        GlobalVariableInfo* const pRenderQualityVariable = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariableOf( gv_renderQuality );
        if ( pRenderQualityVariable == nullptr )
        {
            SW_LOG_ERROR_ID( "ConfigSubsystem.RenderQualityVariableMissing", "gv_renderQuality is not registered - the render quality option cannot reach the engine config" );
            return SubsystemInitResult::Failed;
        }
        pRenderQualityVariable->registerValueChanged( SW_DELEGATE_METHOD( GlobalVariableChangedDelegate, &ConfigSubsystem::onRenderQualityChanged, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void ConfigSubsystem::shutdownSubsystem()
    {
        engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariableOf( gv_renderQuality )->unregisterValueChanged();
    }

    template <typename T>
    ReloadResult ConfigSubsystem::reloadHostConfig( HostConfig<T>& host )
    {
        const unique_ptr<T> pLoaded = host._source->template read<T>();
        if ( pLoaded == nullptr )
        {
            SW_LOG_WARNING_ID( "Config.ReloadInvalid", "Config reload: %# could not be read or is not valid - keeping the previous values", host._source->getPath().c_str() );
            return ReloadResult::Failed;
        }
        if ( overwrite( *host._pValue, std::move( *pLoaded ) ) == false )
            return ReloadResult::Failed;
        _onConfigReloaded.broadcast( T::StaticType()->_fullyQualifiedName );
        return ReloadResult::Reloaded;
    }

    ReloadResult ConfigSubsystem::reloadConfigFile( string_view changedPath )
    {
        ReloadResult result    = ReloadResult::NotTracked;
        const auto   reloadOne = [this, changedPath, &result]( auto& host )
        {
            if ( host._source.has_value() && host._source->usesFile( changedPath ) )
                result = reloadHostConfig( host );
        };
        std::apply( [&reloadOne]( auto&... host )
        { ( reloadOne( host ), ... ); }, _hostConfigs );
        return result;
    }

    vector<ConfigSubsystem::FileSource> ConfigSubsystem::collectFileSources() const
    {
        vector<FileSource> listSource;
        const auto         collectOne = [&listSource]( const auto& host )
        {
            using Config = std::remove_reference_t<decltype( *host._pValue )>;
            if ( host._source.has_value() && host._source->isBaked() == false )
                listSource.push_back( FileSource{ Config::StaticType()->_name, host._source->getPath() } );
        };
        std::apply( [&collectOne]( const auto&... host )
        { ( collectOne( host ), ... ); }, _hostConfigs );
        return listSource;
    }

    bool ConfigSubsystem::overwrite( EngineConfig& existing, EngineConfig&& loaded )
    {
        RenderSettings render                = std::move( loaded._render );
        loaded._render                       = existing._render; // 남은 칸끼리만 견준다
        const TypeInfo&        type          = *EngineConfig::StaticType();
        const expected<string> existingText  = JSONSerializer::serialize( &existing, type );
        const expected<string> loadedText    = JSONSerializer::serialize( &loaded, type );
        const bool             bOtherChanged = existingText.has_value() == false || loadedText.has_value() == false || *existingText != *loadedText;
        if ( bOtherChanged )
            SW_LOG_WARNING_ID( "Config.ReloadNeedsRestart", "엔진 설정은 _render 만 실행 중에 바뀐다 - 다른 칸의 변경은 다시 시작해야 반영된다" );
        return overwrite( existing._render, std::move( render ) );
    }

    bool ConfigSubsystem::tryBeginOverwrite() const
    {
        if ( _writeThread != ThreadUtil::getCurrentThreadNumber() )
        {
            SW_LOG_ERROR_ID( "Config.OverwriteWrongThread", "읽은 설정은 설정 서브시스템을 만든 스레드에서만 덮는다 - 이번 변경은 버린다" );
            return false;
        }
        if ( _writeFence.isBound() )
            _writeFence();
        return true;
    }

    void ConfigSubsystem::onRenderQualityChanged( GlobalVariableInfo* /*pInfo*/ )
    {
        (void)applyRenderQuality( gv_renderQuality.get() );
    }

    bool ConfigSubsystem::applyRenderQuality( const string& tierName )
    {
        HostConfig<EngineConfig>& host = std::get<HostConfig<EngineConfig>>( _hostConfigs );
        if ( host._source.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ConfigSubsystem.RenderQualityBeforeLoad", "Render quality '%#' was chosen before the engine config was loaded", tierName.c_str() );
            return false;
        }
        if ( host._source->getRenderQualityTier() == tierName )
            return true;
        const ConfigSource             source  = host._source->withRenderQualityTier( tierName );
        const unique_ptr<EngineConfig> pLoaded = source.read<EngineConfig>();
        // 단계는 `_render` 안쪽만 바꾼다(`RenderQualityOverride` 가 그 칸으로 감싼다).
        if ( pLoaded == nullptr || overwrite( host._pValue->_render, std::move( pLoaded->_render ) ) == false )
            return false;
        host._source = source;
        _onConfigReloaded.broadcast( EngineConfig::StaticType()->_fullyQualifiedName );
        return true;
    }

    // 설정 서브시스템은 `Config` 다 — 엔진 · 게임 설정을 읽어 자기 자리에 둔다(Resource 가 그 뒤에 서서 팩 루트를 안다).
    SW_ENGINE_SUBSYSTEM( ConfigSubsystem, Startup, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        ConfigSubsystem& configSubsystem = scope.emplaceSubsystem<ConfigSubsystem>();
        // 읽는 것은 초기화이고, 서브시스템 칸(`engine::EngineScopeUtil::getSubsystem<EngineConfig>()`)은 이 자리의 주소를 묶는다. 새 범위라 겹치지 않는다.
        configSubsystem.forEachHostConfig( [&scope, &configSubsystem]( auto& value )
        { (void)scope.exposeMember( configSubsystem, value ); } );
        // 게임에 보이는 조각 - 엔진 설정 안의 자리라 다시 읽어도 주소가 같다.
        EngineConfig& engineConfig = configSubsystem.getHostConfig<EngineConfig>();
        (void)scope.exposeMember( configSubsystem, engineConfig._characterMeshCache );
        (void)scope.exposeMember( configSubsystem, engineConfig._minigame );
    } );

    // 위 공장이 건 설정의 서브시스템 칸(읽기 전용)이다. 엔진 설정은 엔진과 에디터가 읽고, 게임은 게임 설정만 본다.
    SW_ENGINE_SUBSYSTEM_SLOT( EngineConfig );
    SW_ENGINE_SUBSYSTEM_SLOT( GameConfig );
    SW_ENGINE_SUBSYSTEM_SLOT( CharacterMeshCacheSettings ); // 게임 모듈의 캐릭터 메시 캐시가 예산을 읽는다(엔진 설정 전체는 호스트 전용)
    SW_ENGINE_SUBSYSTEM_SLOT( MinigameSettings );           // 게임 모듈의 미니게임 흐름이 쌓기 깊이 한도를 읽는다
} // namespace sw
