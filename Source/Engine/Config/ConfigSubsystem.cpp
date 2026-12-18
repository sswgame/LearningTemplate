#include "pch.h"

#include "Engine/Config/ConfigSubsystem.h"

#include "Core/Base/BuildConfig.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/EngineConfig.h"
#include "Engine/Config/GameConfig.h"
#include "Engine/Config/GameSelection.h"
#include "Engine/Config/PlatformConfigOverride.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Serialization/Format/SchemaOrphanValue.h"
#include "Engine/Serialization/JSON/JSONDocument.h"
#include "Engine/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Serialization/Serializer/ReloadResult.h"
#include "Engine/Serialization/Serializer/XMLSerializer.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "sw/config/ConfigConstants.h"
#include "sw/config/ShippingGameDefaults.h"
#include "sw/config/ShippingHostDefaults.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"

#include <thread>

namespace sw
{
    namespace
    {
        /** @brief @p fileObject 의 키마다 두 쪽 값이 같은 JSON 이면 경로를 담습니다. 파일 쪽이 객체면 안으로 들어간다(구조체 칸). */
        void collectEqualMembers( const JSONValue& fileObject, const JSONValue& left, const JSONValue& right, const string& prefix,
                                  vector<string>& outListKey )
        {
            for ( const string& key : fileObject.getMemberNames() )
            {
                StringBuilder<constant::buffer::kMax256> pathBuilder;
                if ( prefix.empty() == false )
                    pathBuilder.appendFormat( "%#.", prefix );
                pathBuilder.append( key );
                const string    path( pathBuilder.view() );
                const JSONValue fileValue  = fileObject.get( key );
                const JSONValue leftValue  = left.get( key );
                const JSONValue rightValue = right.get( key );
                if ( leftValue.isValid() == false || rightValue.isValid() == false )
                    continue;
                const bool bRecurseIntoMembers = fileValue.isObject() && leftValue.isObject() && rightValue.isObject() && fileValue.getMemberNames().empty() == false;
                if ( bRecurseIntoMembers )
                {
                    collectEqualMembers( fileValue, leftValue, rightValue, path, outListKey );
                    continue;
                }
                // 글로 못 쓰는 값(잘못된 UTF-8)은 같다고 보지 않는다 - 같은 키로 모이면 파일에서 지워진다.
                const expected<string> leftText  = leftValue.dump();
                const expected<string> rightText = rightValue.dump();
                const bool             bBothText = leftText.has_value() && rightText.has_value();
                if ( bBothText && *leftText == *rightText )
                    outListKey.push_back( path );
            }
        }

        struct ConfigSubsystemInternal
        {
            /** @brief 지금 스레드를 가리키는 값입니다(헤더가 `<thread>` 를 들이지 않게 해시로 둔다). */
            static uint64 getCurrentThreadHash() { return static_cast<uint64>( std::hash<std::thread::id>{}( std::this_thread::get_id() ) ); }
        };
    } // namespace
} // namespace sw

// 언리얼 스케일러빌리티 그룹(`sg.*`) · 유니티 품질 단계 자리. 기본 단계 high 는 바탕 값 그대로다. 사용자 옵션 `graphics.renderQuality` 가 값을 넣고(명령줄이 이긴다),
// 바뀌면 엔진 설정을 제자리에서 다시 읽는다(`ConfigSubsystem::applyRenderQuality`).
SW_GLOBAL_VARIABLE( sw::GlobalString, gv_renderQuality, "high",
                    "렌더 품질 단계 — Config/Engine/RenderQuality.json 의 단계 이름 low · medium · high · ultra (사용자 설정 graphics.renderQuality, 엔진 설정 _render 위에 합친다, 빈 글이면 단계 없음)" );

namespace sw
{
    SubsystemInitResult ConfigSubsystem::initializeSubsystem()
    {
        // 읽은 값은 호스트 자리(`getHostEngineConfig` · `getHostGameConfig`)에 담긴다 - 서비스 표가 그 주소를 이미 쥐고 있다.
        // 정적 구성(배포 · 웹 · Android 개발 — 기기에 프로젝트 폴더가 없다)은 디스크의 `Config/` 를 보지 않고 베이크한 JSON(엔진 설정 · 베이크한 게임의 프리셋)만 읽는다.
        // 그래서 배포 실행이 읽는 엔진 쪽 설정은 모두 엔진 설정의 섹션이다(가림 판정 · 자동 렌더 배율 · 송신 조절 · 메모리 예산). 따로 읽는 파일(`readConfig`)은 개발 도구 몫이다.
        if constexpr ( build::kStaticModules )
        {
            EngineConfig probe;
            if ( JSONSerializer::deserialize( &probe, *EngineConfig::StaticType(), shipping_host::kEngineConfigJSON ).isRead() == false )
            {
                SW_LOG_ERROR_ID( "ConfigSubsystem.GeneratedEngineConfigJSONDoes", "The generated EngineConfig JSON does not deserialize - a reflection registrar was dropped at link time" );
                return SubsystemInitResult::Failed;
            }
        }
        // 플랫폼 덮어쓰기 층(`PlatformConfigOverride` — 언리얼 플랫폼 ini 자리)이 엔진 설정 위에 선다. 디스크 구성은 이 플랫폼의 파일(없어도 된다), 정적 구성은 구운 글.
        // 그 위에 고른 품질 단계(`RenderQualityOverride`, `gv_renderQuality`)가 선다 — 디스크 구성은 단계 표 파일, 정적 구성은 구운 표.
        const string       qualityTier  = gv_renderQuality.get();
        const ConfigSource engineSource = build::kStaticModules
                                            ? ConfigSource::baked( shipping_host::kEngineConfigJSON, shipping_host::kEngineConfigPlatformOverrideJSON )
                                                  .withRenderQuality( shipping_host::kRenderQualityJSON, qualityTier )
                                            : ConfigSource::disk( config::kFileRuntimeEngineConfig, PlatformConfigOverride::makeEngineConfigPath() )
                                                  .withRenderQuality( config::kFileRuntimeRenderQuality, qualityTier );
        if ( loadEngineConfig( engineSource ) == nullptr )
            return SubsystemInitResult::Failed;
        // 사용자 설정이 기동 때 저장값을 넣거나 메뉴 · 콘솔이 바꾸면 그 자리에서 다시 읽는다.
        GlobalVariableInfo* const pRenderQualityVariable = engine::getSubsystem<GlobalVariableManager>().findVariable( "gv_renderQuality" );
        if ( pRenderQualityVariable == nullptr )
        {
            SW_LOG_ERROR_ID( "ConfigSubsystem.RenderQualityVariableMissing", "gv_renderQuality is not registered - the render quality option cannot reach the engine config" );
            return SubsystemInitResult::Failed;
        }
        _renderQualitySubscription    = pRenderQualityVariable->registerOnValueChanged( SW_DELEGATE_METHOD( GlobalVariableChangedDelegate, &ConfigSubsystem::onRenderQualityChanged, this ) );
        const ConfigSource gameSource = build::kStaticModules ? ConfigSource::baked( shipping_host::kGameConfigJSON ) : ConfigSource::disk( GameSelection::getConfigPath() );
        if ( loadHostConfig<GameConfig>( gameSource ) == nullptr )
            return SubsystemInitResult::Failed;
        return SubsystemInitResult::Succeeded;
    }

    void ConfigSubsystem::shutdownSubsystem()
    {
        _renderQualitySubscription.reset();
    }

    EngineConfig* ConfigSubsystem::loadEngineConfig( const ConfigSource& source )
    {
        EngineConfig* const pConfig = loadHostConfig<EngineConfig>( source );
        if ( pConfig != nullptr )
        {
            _pEngineSource    = make_unique<ConfigSource>( source );
            _engineLoadThread = ConfigSubsystemInternal::getCurrentThreadHash();
        }
        return pConfig;
    }

    bool ConfigSubsystem::applyRenderQuality( const string& tierName )
    {
        if ( _pEngineSource == nullptr )
        {
            SW_LOG_ERROR_ID( "ConfigSubsystem.RenderQualityBeforeLoad", "Render quality '%#' was chosen before the engine config was loaded", tierName.c_str() );
            return false;
        }
        if ( _pEngineSource->getQualityTier() == tierName )
            return true;
        const ConfigSource source = _pEngineSource->withRenderQuality( _pEngineSource->getQualityTiers(), tierName );
        string             jsonString;
        string             label;
        const ReadResult   read = readSourceText( source, jsonString, label );
        if ( read == ReadResult::Missing )
        {
            SW_LOG_ERROR_ID( "Config.RequiredMissing", "Required config %# was not found at '%#' (relative paths are under the project root)", EngineConfig::StaticType()->_fullyQualifiedName.c_str(),
                             source.getPath().c_str() );
        }
        unique_ptr<EngineConfig> pReloaded = make_unique<EngineConfig>();
        if ( read != ReadResult::Read || readConfigJSON( *pReloaded, jsonString, label.c_str() ) == false )
            return false; // 까닭은 읽기가 남겼다 — 표는 이전 값 그대로다
        // 단계는 `_render` 안쪽만 바꾼다(`RenderQualityOverride` 가 그 칸으로 감싼다). 디스크에서 바뀐 다른 칸은 파일 다시 읽기가 맡는다.
        EngineConfig* const pExisting = getConfig<EngineConfig>();
        SW_ASSERT( pExisting != nullptr );
        if ( overwriteEngineRender( *pExisting, std::move( pReloaded->_render ) ) == false )
            return false;
        *_pEngineSource = source;
        auto iter       = _mapSource.find( getConfigKey<EngineConfig>() );
        if ( iter != _mapSource.end() ) // 디스크 출처면 파일 다시 읽기도 새 단계로 합친다
        {
            iter->second._resolvedQualityPath = resolveQualityPath( source.getQualityTiers(), tierName );
            iter->second._qualityTier         = tierName;
        }
        _onConfigReloaded.broadcast( EngineConfig::StaticType()->_fullyQualifiedName );
        return true;
    }

    bool ConfigSubsystem::overwriteEngineConfig( EngineConfig& existing, EngineConfig& reloaded )
    {
        RenderSettings render                = std::move( reloaded._render );
        reloaded._render                     = existing._render; // 남은 칸끼리만 견준다
        const TypeInfo&        type          = *EngineConfig::StaticType();
        const expected<string> existingText  = JSONSerializer::serialize( &existing, type );
        const expected<string> reloadedText  = JSONSerializer::serialize( &reloaded, type );
        const bool             bOtherChanged = existingText.has_value() == false || reloadedText.has_value() == false || *existingText != *reloadedText;
        if ( bOtherChanged )
            SW_LOG_WARNING_ID( "Config.ReloadNeedsRestart", "엔진 설정은 _render 만 실행 중에 바뀐다 - 다른 칸의 변경은 다시 시작해야 반영된다" );
        return overwriteEngineRender( existing, std::move( render ) );
    }

    bool ConfigSubsystem::overwriteEngineRender( EngineConfig& existing, RenderSettings&& render )
    {
        const bool bWrongThread = _engineLoadThread.has_value() && *_engineLoadThread != ConfigSubsystemInternal::getCurrentThreadHash();
        if ( bWrongThread )
        {
            SW_LOG_ERROR_ID( "Config.EngineConfigWrongThread", "엔진 설정은 처음 읽은 스레드에서만 덮는다 - 이번 변경은 버린다" );
            return false;
        }
        waitWriteFence();
        existing._render = std::move( render );
        return true;
    }

    ReadResult ConfigSubsystem::readSourceText( const ConfigSource& source, string& outJSON, string& outLabel )
    {
        if ( source.isBaked() == false )
        {
            const AbsolutePath resolvedPath         = resolveConfigPath( source.getPath() );
            const AbsolutePath resolvedOverridePath = source.getOverridePath().empty() ? AbsolutePath{} : resolveConfigPath( source.getOverridePath() );
            const AbsolutePath resolvedQualityPath  = resolveQualityPath( source.getQualityTiers(), source.getQualityTier() );
            return readLayeredFile( resolvedPath, resolvedOverridePath, resolvedQualityPath, source.getQualityTier(), outJSON, outLabel );
        }
        outLabel = "baked_config";
        outJSON  = source.getBakedJSON();
        if ( source.getBakedOverrideJSON() != nullptr && applyOverride( string( outJSON ), source.getBakedOverrideJSON(), "baked_config override", outJSON ) == false )
            return ReadResult::Invalid;
        if ( source.getQualityTier().empty() == false &&
             applyQualityTier( string( outJSON ), source.getQualityTiers(), source.getQualityTier(), "baked_config render quality", outJSON ) == false )
            return ReadResult::Invalid;
        return ReadResult::Read;
    }

    void ConfigSubsystem::onRenderQualityChanged( GlobalVariableInfo* pInfo )
    {
        (void)pInfo;
        (void)applyRenderQuality( gv_renderQuality.get() );
    }

    expected<string> ConfigSubsystem::readSectionText( const DiskPath& path, const utf8* pPath, const utf8* pSection )
    {
        // `readConfigFile` 과 같은 `readConfigText` 를 지난다. 날 글을 읽으면 `_base` 를 든 파일이 이 길에서만 모르는 키 오류가 된다.
        string           text;
        const ReadResult read = readConfigText( path, text );
        if ( read == ReadResult::Missing )
            return unexpected( Error{ ErrorKind::NotFound, "the config file is missing", pPath } );
        if ( read != ReadResult::Read )
            return unexpected( Error{ ErrorKind::ExternalFailure, "the config file could not be read, or its _base chain could not be merged", pPath } );
        if ( pSection == nullptr )
            return text;
        const string label = makeSourceLabel( pPath, pSection );
        JSONDocument document;
        if ( document.parse( text, pPath ) == false || document.getRoot().isObject() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the config file is not a JSON object of sections", pPath } );
        const JSONValue section = document.getRoot().get( pSection );
        if ( section.isValid() == false )
            return unexpected( Error{ ErrorKind::NotFound, "the config section is missing", label } );
        if ( section.isObject() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the config section is not a JSON object", label } );
        expected<string> sectionText = section.dump();
        if ( sectionText.has_value() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the config section could not be written back as JSON", label } );
        return sectionText;
    }

    string ConfigSubsystem::makeSourceLabel( const utf8* pPath, const utf8* pSection )
    {
        if ( pSection == nullptr )
            return string( pPath );
        StringBuilder<constant::buffer::kMax256> builder;
        builder.appendFormat( "%#:%#", pPath, pSection );
        return string( builder.view() );
    }

    expected<void> ConfigSubsystem::validateConfig( const void* const pConfig, void ( *const pfnValidate )( const void*, ValidationContext& ), const utf8* const pSourceLabel )
    {
        ValidationContext context( pSourceLabel );
        pfnValidate( pConfig, context );
        return context.toExpected();
    }

    bool ConfigSubsystem::reportConfigValidation( const void* const pConfig, void ( *const pfnValidate )( const void*, ValidationContext& ), const utf8* const pSourceLabel )
    {
        ValidationContext context( pSourceLabel );
        pfnValidate( pConfig, context );
        return context.report();
    }

    bool ConfigSubsystem::readConfigJSON( void* pInstance, const TypeInfo& typeInfo, string_view jsonString, const utf8* pSourceLabel )
    {
        // 키는 대소문자를 무시해 찾고, 철자가 갈린 키(`_Width`)는 경고를 남긴다(`hashed_string::matchesWrittenName`). 문제는 모두 알린다(`SerializeReadParams::reportAs`).
        return JSONSerializer::deserialize( pInstance, typeInfo, jsonString, SerializeReadParams().reportAs( pSourceLabel ), SerializeContext::deriveFromDefault( SerializePurpose::Authoring ) ).isRead();
    }

    bool ConfigSubsystem::readConfigXMLDocument( void* pInstance, const TypeInfo& typeInfo, string_view documentXML, const utf8* pSourceLabel )
    {
        return XMLSerializer::deserialize( pInstance, typeInfo, documentXML, SerializeReadParams().reportAs( pSourceLabel ), SerializeContext::deriveFromDefault( SerializePurpose::Authoring ) ).isRead();
    }

    bool ConfigSubsystem::readConfigXMLElement( void* pInstance, const TypeInfo& typeInfo, const XMLNode& element, const utf8* pSourceLabel )
    {
        // 키는 대소문자까지 맞아야 한다(`readConfigJSON` 과 같다).
        return XMLSerializer::deserialize( pInstance, typeInfo, element, SerializeReadParams().reportAs( pSourceLabel ), SerializeContext::deriveFromDefault( SerializePurpose::Authoring ) ).isRead();
    }

    bool ConfigSubsystem::collectEqualKeys( const void* pLeft, const void* pRight, const TypeInfo& typeInfo, string_view jsonString, vector<string>& outListKey )
    {
        JSONDocument           fileDoc;
        JSONDocument           leftDoc;
        JSONDocument           rightDoc;
        const expected<string> leftText     = JSONSerializer::serialize( pLeft, typeInfo );
        const expected<string> rightText    = JSONSerializer::serialize( pRight, typeInfo );
        const bool             bParseFailed = leftText.has_value() == false || rightText.has_value() == false || fileDoc.parse( jsonString ) == false ||
                                  leftDoc.parse( *leftText ) == false || rightDoc.parse( *rightText ) == false;
        if ( bParseFailed )
            return false;
        collectEqualMembers( fileDoc.getRoot(), leftDoc.getRoot(), rightDoc.getRoot(), string(), outListKey );
        return true;
    }

    ConfigSubsystem::ConfigSubsystem()
        : _pEngineSlot{ make_unique<EngineConfig>() }
        , _pGameSlot{ make_unique<GameConfig>() }
        , _pHostEngineConfig{ static_cast<EngineConfig*>( _pEngineSlot.get() ) }
        , _pHostGameConfig{ static_cast<GameConfig*>( _pGameSlot.get() ) }
    {
    }

    ConfigSubsystem::~ConfigSubsystem() = default;

    unique_ptr<IConfig>* ConfigSubsystem::findHostSlot( const TypeInfo& type )
    {
        if ( &type == EngineConfig::StaticType() )
            return &_pEngineSlot;
        if ( &type == GameConfig::StaticType() )
            return &_pGameSlot;
        return nullptr;
    }

    ReloadResult ConfigSubsystem::reloadConfigFile( string_view changedPath )
    {
        const ComparableDiskPath changedKey = PathText::makeComparableDiskPath( changedPath ); // 출처마다 견주는 고정 쪽은 한 번 접는다
        for ( const auto& [key, source] : _mapSource )
        {
            (void)key;
            const bool bOverrideChanged = ( source._resolvedOverridePath.empty() == false && PathText::isSameDiskPath( changedKey, source._resolvedOverridePath.str() ) ) ||
                                          ( source._resolvedQualityPath.empty() == false && PathText::isSameDiskPath( changedKey, source._resolvedQualityPath.str() ) );
            const bool bSourceChanged = PathText::isSameDiskPath( changedKey, source._resolvedPath.str() ) || bOverrideChanged;
            if ( source._pReload != nullptr && bSourceChanged )
                return source._pReload( *this, source ) ? ReloadResult::Reloaded : ReloadResult::Failed;
        }
        return ReloadResult::NotTracked;
    }

    AbsolutePath ConfigSubsystem::resolveConfigPath( const string& filePath )
    {
        if ( PathText::isAbsolutePath( filePath ) )
            return FileUtil::toDiskPath( filePath );
        return ProcessRoots::get()._project.join( filePath );
    }

    AbsolutePath ConfigSubsystem::resolveProjectPath( string_view relativePath )
    {
        return ProcessRoots::get()._project.join( relativePath );
    }

    ReadResult ConfigSubsystem::readConfigText( const DiskPath& path, string& outJSON )
    {
        string           layerJSON;
        const ReadResult read = FileUtil::readOptionalTextFile( path, layerJSON );
        if ( read != ReadResult::Read )
            return read;
        return PlatformConfigOverride::applyBaseFile( layerJSON, path, outJSON ) ? ReadResult::Read : ReadResult::Invalid;
    }

    ReadResult ConfigSubsystem::readLayeredFile( const AbsolutePath& resolvedPath, const AbsolutePath& resolvedOverridePath, const AbsolutePath& resolvedQualityPath,
                                                 const string& qualityTier, string& outJSON, string& outLabel )
    {
        outLabel              = resolvedPath.str();
        const ReadResult read = readConfigText( resolvedPath, outJSON );
        if ( read != ReadResult::Read )
            return read;
        if ( resolvedOverridePath.empty() == false )
        {
            string           overrideJSON;
            const ReadResult overrideRead = FileUtil::readOptionalTextFile( resolvedOverridePath, overrideJSON );
            if ( overrideRead == ReadResult::Invalid )
                return ReadResult::Invalid;         // 이유는 읽기가 오류로 남겼다
            if ( overrideRead == ReadResult::Read ) // 덮어쓰기 층은 선택이다 — 없으면 바탕만
            {
                const string base = std::move( outJSON );
                if ( applyOverride( base, overrideJSON.c_str(), resolvedOverridePath.c_str(), outJSON ) == false )
                    return ReadResult::Invalid;
                // 합친 글의 모르는 키 · 범위 밖 값은 어느 층에서 왔는지 모른다 — 출처에 층을 모두 적는다.
                outLabel += " + ";
                outLabel += resolvedOverridePath.str();
            }
        }
        if ( qualityTier.empty() )
            return ReadResult::Read;
        // 단계를 골랐으면 표는 필수다 — 없는 표를 "단계 없음" 으로 읽으면 고른 단계가 조용히 무시된다.
        string           tiersJSON;
        const ReadResult tiersRead = FileUtil::readOptionalTextFile( resolvedQualityPath, tiersJSON );
        if ( tiersRead == ReadResult::Missing )
            SW_LOG_ERROR_ID( "Config.RenderQualityMissing", "Render quality tier '%#' was chosen but the tier table %# is missing", qualityTier.c_str(), resolvedQualityPath.c_str() );
        if ( tiersRead != ReadResult::Read )
            return ReadResult::Invalid;
        StringBuilder<constant::buffer::kMax512> qualityLabel;
        qualityLabel.appendFormat( "%#[%#]", resolvedQualityPath.str(), qualityTier );
        const string base = std::move( outJSON );
        if ( applyQualityTier( base, tiersJSON, qualityTier, qualityLabel.c_str(), outJSON ) == false )
            return ReadResult::Invalid;
        outLabel += " + ";
        outLabel += qualityLabel.view();
        return ReadResult::Read;
    }

    bool ConfigSubsystem::applyOverride( const string& baseJSON, const utf8* pOverrideJSON, const utf8* pOverrideLabel, string& outJSON )
    {
        return PlatformConfigOverride::apply( baseJSON, pOverrideJSON, pOverrideLabel, outJSON );
    }

    bool ConfigSubsystem::applyQualityTier( const string& baseJSON, const string& tiersJSON, const string& qualityTier, const utf8* pLabel, string& outJSON )
    {
        return RenderQualityOverride::apply( baseJSON, tiersJSON, qualityTier, pLabel, outJSON );
    }
} // namespace sw

namespace sw
{
    // 설정 표는 Config 서브시스템이다 — 엔진 · 게임 설정을 읽어 자기 자리에 둔다(Resource 가 그 뒤에 서서 팩 루트를 안다).
    SW_ENGINE_SUBSYSTEM( ConfigSubsystem, Process, Startup, (), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        ConfigSubsystem& configManager = scope.emplaceSubsystem<ConfigSubsystem>();
        (void)build;
        // 호스트 설정 둘은 Config 가 소유한다 - 읽는 것은 Config 의 초기화이고, 서브시스템 칸(`engine::getSubsystem<EngineConfig>()`)은 이 자리의 주소를 묶는다.
        (void)scope.exposeMember( configManager, configManager.getHostEngineConfig() );                     // 새 범위 - 겹치지 않는다
        (void)scope.exposeMember( configManager, configManager.getHostGameConfig() );                       // 새 범위 - 겹치지 않는다
        (void)scope.exposeMember( configManager, configManager.getHostEngineConfig()._characterMeshCache ); // 게임에 보이는 조각 - 엔진 설정 안의 자리라 다시 읽어도 주소가 같다
        (void)scope.exposeMember( configManager, configManager.getHostEngineConfig()._minigame );           // 게임에 보이는 조각 - 같은 자리
    } );

    // 위 공장이 건 호스트 설정 둘의 서브시스템 칸(읽기 전용). 정적 활성본(`EngineConfig::getActive()` 따위)을 대신한다 — 다시 읽기는 같은 자리에서 일어나 칸의 주소가 바뀌지 않는다.
    // 엔진 설정은 엔진과 에디터가 읽고, 게임은 게임 설정만 본다.
    SW_ENGINE_SUBSYSTEM_SLOT( EngineConfig, HostOnly );
    SW_ENGINE_SUBSYSTEM_SLOT( GameConfig, GameVisible );
    SW_ENGINE_SUBSYSTEM_SLOT( CharacterMeshCacheSettings, GameVisible ); // 게임 모듈의 캐릭터 메시 캐시가 예산을 읽는다(엔진 설정 전체는 호스트 전용)
    SW_ENGINE_SUBSYSTEM_SLOT( MinigameSettings, GameVisible );           // 게임 모듈의 미니게임 흐름이 쌓기 깊이 한도를 읽는다
} // namespace sw
