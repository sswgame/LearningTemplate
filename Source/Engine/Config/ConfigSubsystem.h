/**
 * @file ConfigSubsystem.h
 * @brief Config/ 의 호스트 JSON(EngineConfig 등)을 관리합니다. Content/ 팩 에셋이 아니므로 AssetManager 와 분리합니다.
 *
 * @note 설정을 구분하는 것은 타입입니다. 이름 문자열이 아닙니다. 키는 `T::StaticType()->_fullyQualifiedName` 에서
 *       만듭니다. 호출부마다 이름을 손으로 적으면 한 곳만 철자가 어긋나도 `getConfig` 가 조용히 nullptr 을 반환하고,
 *       이름의 해시를 키로 쓰면 이름이 달라도 해시가 같을 때 같은 항목을 가리킵니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Config/IConfig.h"

#include "Foundation/Reflection/ReflectionFwd.h"

#include <type_traits>
#include <utility>

namespace sw
{
    enum class ReloadResult : uint8; // 선언에만 쓴다(`reloadConfigFile`) — 값을 보는 쪽이 `ReloadResult.h` 를 포함한다

    class ValidationContext;
    class XMLNode;

    template <typename T>
    class ConfigFileID;

    struct GlobalVariableInfo;
} // namespace sw

namespace sw
{
    /** @brief 설정 하나를 파일에서 다시 읽었다는 알림입니다. 인자는 설정 타입의 이름(`T::StaticType()->_fullyQualifiedName`)입니다. */
    using ConfigReloadedDelegate = MulticastDelegate<void( const hashed_string& configTypeName )>;
    /** @brief 이미 읽은 설정 객체를 제자리에서 덮기 직전에 부르는 울타리입니다 — 그 값을 읽는 다른 스레드(렌더 스레드)가 받은 일을 끝낼 때까지 기다린다. */
    using ConfigWriteFenceDelegate = Delegate<void()>;

    /** @brief 설정 형식이 칸 사이의 규칙을 스스로 검사하는지입니다(`void validate( ValidationContext& ) const`). 칸 하나의 범위는 `PROPERTY( Min/Max )` 다. */
    template <typename T, typename = void>
    struct HasConfigValidate : std::false_type
    {
    };
    template <typename T>
    struct HasConfigValidate<T, std::void_t<decltype( std::declval<const T&>().validate( std::declval<ValidationContext&>() ) )>> : std::true_type
    {
    };

    /**
     * @brief 호스트 설정 하나를 어디서 읽는지입니다. `disk`(파일 경로)와 `baked`(configure 때 베이크한 JSON) 두 값뿐입니다.
     * @details 출처를 호출 서명에 둔다. "디스크에 없으면 베이크한 JSON" 같은 연결은 만들 수 없다 — 부르는 쪽(빌드 구성)이 하나를 고른다.
     *          덮어쓰기 층(`PlatformConfigOverride`)은 같은 출처 종류 안에서만 붙는다 — 디스크 바탕에는 디스크 덮어쓰기 파일(없어도 된다), 구운 바탕에는 구운 덮어쓰기 글(없으면 nullptr).
     *          품질 단계 층(`RenderQualityOverride`, `withRenderQuality`)은 그 위에 선다 — 순서는 바탕 → 플랫폼 → 품질 단계다(언리얼 스케일러빌리티 그룹이 플랫폼 ini 뒤에 서는 것과 같다).
     */
    class ConfigSource
    {
    public:
        /** @param overridePath 바탕 위에 덮을 선택 파일입니다(비면 덮어쓰기 층이 없다). 파일이 없으면 바탕만 읽는다. */
        [[nodiscard]] static ConfigSource disk( string path, string overridePath = string() )
        {
            return ConfigSource( false, std::move( path ), std::move( overridePath ), nullptr, nullptr );
        }
        /**
         * @param pJSON 구운 바탕 글입니다. nullptr 이면 멈춘다 — 출처 종류를 글 포인터로 가르면 널이 조용히 경로 빈 디스크 출처가 된다.
         * @param pOverrideJSON 바탕 위에 덮을 구운 글입니다(nullptr 이면 덮어쓰기 층이 없다).
         */
        [[nodiscard]] static ConfigSource baked( const utf8* pJSON, const utf8* pOverrideJSON = nullptr )
        {
            if ( pJSON == nullptr )
                reportFatalError( "ConfigSource::baked got no baked JSON (the generated constant is missing)" );
            return ConfigSource( true, string(), string(), pJSON, pOverrideJSON );
        }

        /**
         * @brief 품질 단계 층을 더한 사본입니다. @p tiers 는 디스크 출처면 단계 표 파일 경로, 구운 출처면 구운 단계 표 글입니다. @p tierName 이 비면 층이 없다(바탕 그대로).
         * @details 단계 이름이 있으면 표는 필수다 — 표가 없거나 그 단계가 없으면 로드 오류다(고른 단계가 조용히 무시되지 않게).
         */
        [[nodiscard]] ConfigSource withRenderQuality( string tiers, string tierName ) const
        {
            ConfigSource source  = *this;
            source._qualityTiers = std::move( tiers );
            source._qualityTier  = std::move( tierName );
            return source;
        }

        [[nodiscard]] bool          isBaked() const { return _bBaked == SW_TRUE; }
        [[nodiscard]] const string& getPath() const { return _path; }
        [[nodiscard]] const string& getOverridePath() const { return _overridePath; }
        [[nodiscard]] const utf8*   getBakedJSON() const { return _pBakedJSON; }
        [[nodiscard]] const utf8*   getBakedOverrideJSON() const { return _pBakedOverrideJSON; }
        /** @brief 품질 단계 표 — 디스크 출처면 파일 경로, 구운 출처면 글입니다(`withRenderQuality`). */
        [[nodiscard]] const string& getQualityTiers() const { return _qualityTiers; }
        /** @brief 고른 품질 단계 이름입니다. 비면 품질 단계 층이 없다. */
        [[nodiscard]] const string& getQualityTier() const { return _qualityTier; }

    private:
        ConfigSource( bool bBaked, string path, string overridePath, const utf8* pBakedJSON, const utf8* pBakedOverrideJSON )
            : _bBaked{ bBaked ? SW_TRUE : SW_FALSE }
            , _path{ std::move( path ) }
            , _overridePath{ std::move( overridePath ) }
            , _pBakedJSON{ pBakedJSON }
            , _pBakedOverrideJSON{ pBakedOverrideJSON }
        {
        }

    private:
        uint8       _bBaked : 1; ///< `baked` 로 만들었다(글 포인터로 가르지 않는다)
        string      _path;
        string      _overridePath;
        const utf8* _pBakedJSON;
        const utf8* _pBakedOverrideJSON;
        string      _qualityTiers;
        string      _qualityTier;
    };
} // namespace sw

namespace sw
{
    struct EngineConfig;
    struct GameConfig;
    struct RenderSettings;

    /**
     * @class ConfigSubsystem
     * @brief 호스트 설정(EngineConfig, GameConfig 등)의 테이블입니다. 파일에서 읽은 설정은 그 경로를 기억해 실행 중에 다시 읽을 수 있습니다
     *        (`reloadConfigFile`. 에디터의 설정 파일 감시가 부릅니다).
     * @details 호스트 설정 둘(`EngineConfig` · `GameConfig`)의 소유자는 이 표다. 서비스 표(`engine::getSubsystem<EngineConfig>()`)가 기동 초기화 전에 주소를
     *          묶어야 해서, 값이 읽히기 전부터 자리(`getHostEngineConfig` · `getHostGameConfig`)가 있고 읽으면 그 자리에 담긴다 — 다시 읽기도 제자리라
     *          주소는 이 표가 사는 동안 바뀌지 않는다. 정적 사본(`setActive`)을 따로 두지 않으므로 표가 둘이면 설정도 둘이다.
     */
    class SW_API ConfigSubsystem : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        static constexpr const utf8*               kSubsystemName    = "Config";
        static constexpr SubsystemModuleVisibility kModuleVisibility = SubsystemModuleVisibility::HostModules; ///< 에디터의 설정 감시 · 프로젝트 설정 창이 찾는다(게임 모듈은 볼 이유가 없다)
        ConfigSubsystem();
        ~ConfigSubsystem() override;
        ConfigSubsystem( const ConfigSubsystem& )            = delete;
        ConfigSubsystem& operator=( const ConfigSubsystem& ) = delete;
        /**
         * @brief 호스트가 서비스 표에 걸 엔진 설정의 자리입니다(`engine::getSubsystem<EngineConfig>()` 가 이것을 돌려준다).
         * @details 값은 `initializeSubsystem` 이 읽은 뒤에야 쓸 수 있다 — 그 전에는 빈 형식(0)이다. 주소는 이 표가 사는 동안 같다.
         */
        [[nodiscard]] EngineConfig& getHostEngineConfig() const { return *_pHostEngineConfig; }
        /** @brief 호스트가 서비스 표에 걸 게임 프리셋의 자리입니다. 읽기 전에 쓰면 Debug 어서션(`DataPath` 가 비어 있다). 나머지는 `getHostEngineConfig` 와 같다. */
        [[nodiscard]] GameConfig& getHostGameConfig() const { return *_pHostGameConfig; }
        /**
         * @brief 기동 순서의 자리 — 프로젝트 루트를 기준으로 엔진 · 게임 설정(EngineConfig · GameConfig)을 읽어 호스트 자리에 둡니다.
         * @details 틀린 설정 파일은 실패다(키 이름은 이미 오류로 남았다) — 기본값으로 뜨면 고친 값이 무시된 것을 아무도 모른다. Dev 는 빌드의 게임(`GameSelection`)
         *          파일만 읽는다. 배포 구성은 생성된 JSON 을 읽으며, 그것이 역직렬화되지 않으면(정적 링크에서 리플렉션 등록기가 빠졌다) 실패로 드러낸다.
         */
        SubsystemInitResult initializeSubsystem() override;
        /** @brief 품질 단계 변수(`gv_renderQuality`)에 건 훅을 뗍니다. */
        void        shutdownSubsystem() override;
        const utf8* getSubsystemName() const override { return kSubsystemName; }

        /**
         * @brief 설정 하나를 파일에서 읽어 등록합니다. 테이블에 이미 같은 타입이 있으면 덮어씁니다.
         * @param overridePath 바탕 위에 덮을 선택 파일입니다(`PlatformConfigOverride::apply` 규칙). 비었거나 파일이 없으면 바탕만 읽는다. 둘 중 어느 파일이 바뀌어도 다시 읽는다.
         * @param qualityPath 그 위에 덮을 품질 단계 표 파일입니다(`RenderQualityOverride`). @p qualityTier 가 비면 층이 없고, 있으면 표는 필수다. 표가 바뀌어도 다시 읽는다.
         * @param qualityTier 고른 품질 단계 이름입니다.
         * @return 없으면 `Missing`(로그 없음, 부르는 쪽이 기본값을 쓴다), 틀렸으면 `Invalid`(키 이름과 함께 오류를 남겼다)
         * @note 없는 파일은 정상 상태라 `readOptionalTextFile` 한 번으로 읽는다(있는지 묻고 읽지 않는다 - R7).
         */
        template <typename T>
        [[nodiscard]] ReadResult loadConfigFile( const string& filePath, const string& overridePath = string(), const string& qualityPath = string(),
                                                 const string& qualityTier = string() )
        {
            static_assert( std::is_base_of_v<IConfig, T>, "T must inherit from IConfig" );

            const AbsolutePath resolvedPath         = resolveConfigPath( filePath );
            const AbsolutePath resolvedOverridePath = overridePath.empty() ? AbsolutePath{} : resolveConfigPath( overridePath );
            const AbsolutePath resolvedQualityPath  = resolveQualityPath( qualityPath, qualityTier );
            string             jsonString;
            string             label;
            const ReadResult   read = readLayeredFile( resolvedPath, resolvedOverridePath, resolvedQualityPath, qualityTier, jsonString, label );
            if ( read != ReadResult::Read )
                return read; // 없으면 Missing, 틀리면 Invalid(이유는 읽기 · 합치기가 오류로 남겼다)
            if ( loadConfigFromDetachedText<T>( jsonString, label.c_str() ) == false )
                return ReadResult::Invalid;
            _mapSource[getConfigKey<T>()] = HotReloadKind{ resolvedPath, resolvedOverridePath, resolvedQualityPath, qualityTier, T::StaticType()->_name,
                                                           SW_DEV_ONLY_FUNCTION( &ConfigSubsystem::reloadFromSource<T> ) }; // 배포는 다시 읽지 않는다
            return ReadResult::Read;
        }

        /**
         * @brief 호스트 엔진 설정을 @p source 에서 읽고 그 출처를 기억합니다(`applyRenderQuality` 가 같은 출처에 단계만 바꿔 다시 읽는다). 결과는 `loadHostConfig` 와 같습니다.
         */
        EngineConfig* loadEngineConfig( const ConfigSource& source );
        /**
         * @brief 품질 단계를 @p tierName 으로 바꿔 엔진 설정의 `_render` 만 제자리에서 덮고 `onConfigReloaded` 를 알립니다(언리얼 `ScalabilityQuality` 즉시 적용 자리).
         * @details 사용자 옵션 `graphics.renderQuality` 가 `gv_renderQuality` 를 바꾸면 이것이 불린다(기동 때 저장값 적용 포함). 같은 단계면 아무것도 하지 않는다.
         *          단계 층은 형식상 `_render` 밖을 못 바꾸므로 다른 칸은 그대로 둔다(울타리 없이 읽는 워커가 있다). `loadEngineConfig` 를 부른 스레드가 아니면 모든 구성에서 오류를 남기고 false 다(`Config.EngineConfigWrongThread`).
         *          읽지 못하면(없는 단계 · 모르는 키 — 오류를 남겼다) 이전 값과 이전 단계를 그대로 둔다. 디스크 출처면 파일 다시 읽기도 새 단계로 합친다.
         * @return 반영했거나 이미 그 단계면 true, `loadEngineConfig` 전이거나 읽지 못했으면 false 입니다.
         */
        [[nodiscard]] bool applyRenderQuality( const string& tierName );

        /** @brief `loadConfigFile` 이 `Loaded` 이면 true 입니다. */
        template <typename T>
        [[nodiscard]] bool loadConfig( const string& filePath )
        {
            return loadConfigFile<T>( filePath ) == ReadResult::Read;
        }

        /**
         * @brief 파일에서 읽은 설정 중 경로(바탕 · 덮어쓰기 · 품질 단계 표 파일)가 @p changedPath 인 것을 제자리에서 다시 읽고 `onConfigReloaded` 를 알립니다.
         * @details 설정 객체는 바꾸지 않고 값만 덮어쓴다(엔진 설정은 `_render` 만, `overwriteEngineConfig`). 기동 때 받아 둔 포인터(`Engine::_pEngineConfig`)가 그대로 유효하다. JSON 이
         *          깨졌으면 경고를 남기고 이전 값을 그대로 둔다. 경로는 `PathText::isSameDiskPath` 로 비교한다.
         * @return 다시 읽었으면 `Reloaded`, 파일에서 읽은 설정이 아닌 경로면 `NotTracked`, 깨진 파일이면(오류를 남겼다) `Failed`
         */
        [[nodiscard]] ReloadResult reloadConfigFile( string_view changedPath );
        /**
         * @brief 이미 읽은 설정을 제자리에서 덮기 직전에 부를 울타리를 겁니다(빈 델리게이트면 뗀다). 엔진 렌더러가 "받은 패킷을 모두 끝낸다"(`RenderThread::pollPackets`)를 건다.
         * @details 렌더 스레드는 앞 패킷을 그리는 동안 `EngineConfig::_render` 를 직접 읽는다(텍스처 업로드 상한 · 그림자 칸 하한 · 컬링 슬롯 · PSO 예산). 게임 스레드가 그 사이에 덮으면
         *          찢어진 값을 읽는다 — 덮기를 이 울타리 뒤(렌더 스레드가 앞 패킷을 끝냈고 다음 패킷은 아직 게임 스레드에 있다)로 미룬다. 언리얼이 렌더 스레드가 읽는 값을
         *          `FlushRenderingCommands` 뒤에만 바꾸는 것과 같다. 첫 읽기 · 읽지 못한 다시 읽기는 덮지 않으므로 기다리지 않는다. 덮기는 게임 스레드에서만 한다.
         */
        void setWriteFence( ConfigWriteFenceDelegate fence ) { _writeFence = std::move( fence ); }
        /** @brief 설정을 다시 읽을 때마다 호출되는 델리게이트입니다. */
        ConfigReloadedDelegate& onConfigReloaded() { return _onConfigReloaded; }
        /** @brief 다시 읽을 수 있는(파일에서 읽은) 설정 수입니다. */
        uint32 getReloadableCount() const { return static_cast<uint32>( _mapSource.size() ); }
        /**
         * @brief 파일에서 읽은 설정마다 (리플렉션 타입 이름, 찾은 경로)를 넘깁니다. 순서는 정하지 않는다.
         * @details 편집기의 프로젝트 설정 창이 이것으로 페이지를 만든다 — 읽힌 설정이 곧 고칠 수 있는 설정이다(언리얼 Project Settings 가 로드된 설정 객체에서 페이지를 만드는 것과 같다).
         */
        template <typename Func>
        void forEachFileSource( Func&& func ) const
        {
            for ( const auto& [key, source] : _mapSource )
            {
                (void)key;
                func( source._typeName, string_view( source._resolvedPath.str() ) );
            }
        }

        // 호스트가 기동 때 만든 테이블은 엔진 기동 범위의 서브시스템이다 — 엔진은 `engine::findSubsystem<ConfigSubsystem>()`, 에디터는 모듈 호스트가 에디터 서비스 범위에
        // 건 것을 `editor::findSubsystem<ConfigSubsystem>()` 로 찾는다(정적 창구를 두지 않는다). 서비스 목록에 올리지 않은 것은 게임 모듈이 볼 이유가 없기 때문이다.

        /**
         * @brief 설정 하나를 JSON 본문에서 엄격하게(`readConfigJSON`) 읽어 등록합니다. 틀리면 테이블을 바꾸지 않습니다.
         * @details 이미 같은 타입이 있으면(호스트 자리 포함) 그 객체에 값으로 덮어쓴다 — 서비스 표가 쥔 주소가 바뀌지 않는다.
         */
        template <typename T>
        [[nodiscard]] bool loadConfigFromDetachedText( const string& jsonString, const utf8* pSourceLabel = "json" )
        {
            static_assert( std::is_base_of_v<IConfig, T>, "T must inherit from IConfig" );

            unique_ptr<T> newConfig = make_unique<T>();
            if ( readConfigJSON( *newConfig, jsonString, pSourceLabel ) == false )
                return false;
            const uint32 key  = getConfigKey<T>();
            auto         iter = _mapConfig.find( key );
            if ( iter != _mapConfig.end() )
            {
                if ( overwriteLoaded( *static_cast<T*>( iter->second.get() ), *newConfig ) == false )
                    return false;
            }
            else
            {
                unique_ptr<IConfig>* pHostSlot = findHostSlot( *T::StaticType() );
                if ( pHostSlot != nullptr )
                {
                    *static_cast<T*>( pHostSlot->get() ) = std::move( *newConfig ); // 서비스 표가 이 주소를 쥐고 있다 — 새 객체로 바꾸지 않고 자리에 담는다
                    _mapConfig[key]                      = std::move( *pHostSlot );
                }
                else
                {
                    _mapConfig[key] = std::move( newConfig );
                }
            }
            SW_LOG_INFO_ID( "ConfigSubsystem.ConfigLoadedSuccessfully", "Config loaded successfully from %#", pSourceLabel );
            return true;
        }

        /**
         * @brief 선택 설정 하나를 @p source 에서 읽어 등록합니다. 없는 것을 `Missing` 으로 돌려주고 로그는 남기지 않습니다.
         * @details `disk` 는 `loadConfigFile` 과 같다. `baked` 는 베이크한 JSON 을 읽으며 없음이 없다(읽으면 `Loaded`, 틀리면 `Invalid`).
         *          없어도 되는 설정만 쓴다 — 없을 때 무엇을 할지는 부르는 쪽이 정하되 `T{}` 를 대신 만들어 쓰지 않는다.
         */
        template <typename T>
        [[nodiscard]] ReadResult loadOptionalConfig( const ConfigSource& source )
        {
            if ( source.isBaked() == false )
                return loadConfigFile<T>( source.getPath(), source.getOverridePath(), source.getQualityTiers(), source.getQualityTier() );
            string           jsonString;
            string           label;
            const ReadResult read = readSourceText( source, jsonString, label );
            if ( read != ReadResult::Read )
                return read;
            return loadConfigFromDetachedText<T>( jsonString, label.c_str() ) ? ReadResult::Read : ReadResult::Invalid;
        }

        /**
         * @brief 필수 호스트 설정 하나를 @p source 에서 읽어 등록하고 포인터를 반환합니다. 없거나 틀리면 nullptr 이고, 부르는 쪽이 기동을 멈춥니다.
         * @details 파일이 없는 것도 오류다(경로와 함께 남긴다). 베이크한 JSON · `T{}` 로 조용히 대신하지 않는다 — 고친 값이 무시되거나 틀린 상태로 서는 것을 아무도 모른다.
         *          틀린 파일(모르는 키, 읽지 못한 값, 범위 밖)의 오류는 키 이름과 함께 이미 남았다. 출처는 빌드 구성이 고른다(Shipping 은 `baked`, 그 밖은 `disk`).
         */
        template <typename T>
        [[nodiscard]] T* loadHostConfig( const ConfigSource& source )
        {
            static_assert( std::is_base_of_v<IConfig, T>, "T must inherit from IConfig" );

            const utf8* const pTypeName = T::StaticType()->_fullyQualifiedName.c_str();
            const ReadResult  result    = loadOptionalConfig<T>( source );
            if ( result == ReadResult::Missing )
            {
                SW_LOG_ERROR_ID( "Config.RequiredMissing", "Required config %# was not found at '%#' (relative paths are under the project root)", pTypeName, source.getPath().c_str() );
                return nullptr;
            }
            if ( result == ReadResult::Invalid )
                return nullptr;
            SW_LOG_TRACE_ID( "ConfigSubsystem.Source", "%# source=%#", pTypeName, source.isBaked() ? "baked" : source.getPath().c_str() );
            return getConfig<T>();
        }

        /** @brief 등록된 설정을 반환합니다. 아직 없으면 nullptr 입니다. */
        template <typename T>
        T* getConfig() const
        {
            static_assert( std::is_base_of_v<IConfig, T>, "T must inherit from IConfig" );

            const auto iter = _mapConfig.find( getConfigKey<T>() );
            if ( iter != _mapConfig.end() )
                return static_cast<T*>( iter->second.get() );
            return nullptr;
        }

        /**
         * @brief 설정 하나를 파일에서 읽어 @p outConfig 에 담습니다. 테이블에 등록하지 않습니다.
         * @details 모듈이 정의한 설정 타입은 이쪽으로 읽어 그 모듈의 객체(서비스 · 키트)가 소유한다. 이 매니저는 엔진 서비스라 모듈보다 오래 사는데, 모듈이 내려간 뒤 그 타입의
         *          객체를 소멸시키면 가상 소멸자가 사라진 이미지로 들어가 죽는다. 등록하지 않으면 그럴 객체도 `_mapSource` 의 다시 읽는 함수(모듈 코드)도 남지 않는다.
         *          매니저의 상태를 쓰지 않아 static 이다 — 매니저가 보이지 않는 게임 모듈(`SubsystemModuleVisibility::HostModules`)도 읽는다.
         *          경로는 부르는 쪽이 경계에서 한 번 푼다. 프로젝트 루트 상대 글은 `resolveConfigPath` 를 거치고, 이미 절대인 경로는 그대로 넘긴다.
         * @return 없으면 `Missing`(로그 없음), 틀렸으면 `Invalid`(키 이름과 함께 오류를 남겼다)
         * @note 없는 파일은 정상 상태라 `readOptionalTextFile` 한 번으로 읽는다(있는지 묻고 읽지 않는다 - R7).
         */
        template <typename T>
        [[nodiscard]] static ReadResult readConfigFile( T& outConfig, const DiskPath& path )
        {
            // 표에 등록하지 않으므로 IConfig 가 아니어도 된다(리플렉션 StaticType 만 쓴다) — 에디터 테마 · 패널 파일 같은 값 형식도 읽는다.
            string           jsonString;
            const ReadResult read = readConfigText( path, jsonString );
            if ( read != ReadResult::Read )
                return read; // 없으면 Missing, 틀리면 Invalid(이유는 읽기 · 바탕 합치기가 오류로 남겼다)
            if ( readConfigJSON( outConfig, jsonString, path.c_str() ) == false )
                return ReadResult::Invalid;
            SW_LOG_INFO_ID( "ConfigSubsystem.ConfigLoadedSuccessfully", "Config loaded successfully from %#", path.c_str() );
            return ReadResult::Read;
        }

        /**
         * @brief 설정 파일 하나의 글을 읽고, 맨 위에 `_base` 가 있으면 바탕 사슬 위에 덮은 글을 @p outJSON 에 씁니다(규칙은 `PlatformConfigOverride::applyBaseFile` 한 곳).
         * @details 디스크에서 설정을 읽는 길(`readConfigFile` · `loadConfigFile` · `readConfig`)은 모두 이 함수를 지난다. 한쪽만 바탕을 합치면 같은 파일이 읽는 길에 따라 다른 값이 된다.
         * @return 없으면 `Missing`(로그 없음), 읽지 못했거나 바탕을 합치지 못하면 `Invalid`(오류를 남겼다)
         */
        [[nodiscard]] static ReadResult readConfigText( const DiskPath& path, string& outJSON );

        /**
         * @brief 설정 파일의 경로입니다. 절대 경로면 그대로, 상대 경로면 프로젝트 루트(`ProcessRoots::_project`) 아래다 - 한 곳이다.
         * @details 예전에는 작업 폴더 → 프로젝트 → 실행 파일 폴더를 차례로 찾았다(띄운 자리에 따라 다른 설정 파일을 읽었다). 있는지는 묻지 않는다 - 읽기가 답한다.
         */
        [[nodiscard]] static AbsolutePath resolveConfigPath( const string& filePath );
        /** @brief 프로젝트 루트(`ProcessRoots::_project`) 아래의 @p relativePath 입니다(`readConfig`). 루트 표 헤더를 이 헤더에 들이지 않으려고 .cpp 에 둔다. */
        [[nodiscard]] static AbsolutePath resolveProjectPath( string_view relativePath );

        /**
         * @brief 자리가 정해진 설정(`ConfigFileID` — 파일 하나 또는 파일 안의 섹션 하나)을 읽습니다. 자리가 곧 형식이라 모르는 키 · 빠진 필수 칸 · 범위 밖 값 · 형식의 규칙(`validate`)이 모두 오류입니다(`parseConfig`).
         * @return 파일이나 섹션이 없으면 `NotFound`(로그 없음 — 없어도 되는 설정은 부르는 쪽이 가른다), 틀렸으면 `InvalidArgument`(칸 이름은 로그에 남았다)입니다. 대상 글은 `경로` 또는 `경로:섹션` 이다.
         */
        template <typename T>
        [[nodiscard]] static expected<T> readConfig( const ConfigFileID<T>& file )
        {
            return readConfigAt<T>( resolveProjectPath( file.getPath() ), file.getPath(), file.getSection() );
        }
        /** @brief 디스크 경로를 받는 `readConfig` 입니다(테스트). @p pPathLabel 은 오류 대상 · 로그에 적을 경로 글입니다. */
        template <typename T>
        [[nodiscard]] static expected<T> readConfigAt( const DiskPath& path, const utf8* pPathLabel, const utf8* pSection )
        {
            const expected<string> text = readSectionText( path, pPathLabel, pSection );
            if ( text.has_value() == false )
                return unexpected( text.error() );
            const string label = makeSourceLabel( pPathLabel, pSection );
            return parseConfig<T>( *text, label.c_str() );
        }
        /** @brief 설정 자리의 표시 글입니다 — 섹션이 없으면 @p pPath, 있으면 `경로:섹션`(`readConfig` 의 오류 대상 · 로그 출처). */
        [[nodiscard]] static string makeSourceLabel( const utf8* pPath, const utf8* pSection );
        /** @brief `readConfig` 의 글 판입니다(테스트). */
        template <typename T>
        [[nodiscard]] static expected<T> parseConfig( string_view jsonString, const utf8* pSourceLabel )
        {
            T config{};
            // 형식의 검사는 로그 대신 오류 값으로 돌려준다 — 형식 지정 `readConfigJSON` 은 검사 결과를 로그로 낸다.
            if ( readConfigJSON( &config, *T::StaticType(), jsonString, pSourceLabel ) == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "the config has an unknown key, a missing key or a bad value (the log names it)", pSourceLabel } );
            if constexpr ( HasConfigValidate<T>::value )
            {
                const expected<void> valid = validateConfig( &config, &ConfigSubsystem::callValidate<T>, pSourceLabel );
                if ( valid.has_value() == false )
                    return unexpected( valid.error() );
            }
            return config;
        }

        /**
         * @brief 설정 JSON 하나를 @p pInstance 에 엄격하게 읽습니다.
         * @details 모르는 키, 대소문자만 다른 키, 읽지 못한 값, 빠진 필수 칸(`PROPERTY( Required )` — 구조체 칸 · 구조체 목록 원소 안까지), `PROPERTY( Min/Max )` 밖 숫자를 모두 키 이름과 @p pSourceLabel 로 오류 로그에 남기고
         *          false 를 반환한다(첫 오류에서 멈추지 않는다. 한 번에 다 고치게 하려는 것이다). 설정이 아닌 리플렉션 타입(`EditorToolDefaults`)도 이 함수로 읽는다.
         *          구조체 필드 안의 모르는 키는 바깥 필드 이름과 본문으로 표시된다.
         */
        [[nodiscard]] static bool readConfigJSON( void* pInstance, const TypeInfo& typeInfo, string_view jsonString, const utf8* pSourceLabel );
        /** @brief 설정 형식의 검사(@p pfnValidate)를 돌려 오류 값으로 돌려줍니다(`ValidationContext::toExpected`). 템플릿이 ValidationContext 정의를 끌어오지 않게 .cpp 에 둔다. */
        [[nodiscard]] static expected<void> validateConfig( const void* pConfig, void ( *pfnValidate )( const void*, ValidationContext& ), const utf8* pSourceLabel );
        /** @brief 설정 형식의 검사(@p pfnValidate)를 돌려 결과를 로그로 냅니다(`ValidationContext::report`). 오류가 없으면 true 입니다. */
        [[nodiscard]] static bool reportConfigValidation( const void* pConfig, void ( *pfnValidate )( const void*, ValidationContext& ), const utf8* pSourceLabel );
        /**
         * @brief 설정 XML 요소 하나(`<Engine _windowTitle="…"/>` — 속성과 자식이 칸)를 @p pInstance 에 엄격하게 읽습니다.
         * @details 모르는 속성 · 자식, 읽지 못한 값, 빠진 필수 칸(`PROPERTY( Required )`, 맨 위 칸만), 범위 밖 숫자를 모두 오류 로그에 남기고 false 를 반환한다.
         *          요소의 이름은 보지 않는다 — 부르는 쪽이 이름으로 찾은 요소다. 한 파일 안의 요소 하나를 소유하는 설정(`PackEngineSettings`)과 프로젝트 설정 창이 같은 규칙으로 읽는다.
         */
        [[nodiscard]] static bool readConfigXMLElement( void* pInstance, const TypeInfo& typeInfo, const XMLNode& element, const utf8* pSourceLabel );
        /**
         * @brief 루트가 타입 이름인 설정 XML 문서를 `readConfigXMLElement` 규칙으로 읽습니다.
         * @details 파일이 곧 그 타입 하나인 표(`Skeleton`, `MeshLODSettings` …)의 길이다. 루트 이름이 다르면 다른 종류의 파일이다 — `Xml.WrongRoot` 로 멈춘다.
         */
        [[nodiscard]] static bool readConfigXMLDocument( void* pInstance, const TypeInfo& typeInfo, string_view documentXML, const utf8* pSourceLabel );

        /**
         * @brief `readConfigJSON` 의 타입 지정 버전입니다. 형식이 칸 사이 규칙을 가지면(`HasConfigValidate`) 읽은 뒤 그 검사도 돌려 결과를 로그로 냅니다.
         * @details 파일 읽기 · 구운 글 · 다시 읽기 · 층 합치기가 모두 이 길을 지나므로, 검사를 부르는 쪽마다 따로 적지 않는다(`EngineConfig::validate`).
         *          새 값에 읽고 검사까지 통과해야 @p outConfig 에 옮긴다(`StagedRead`). 틀린 칸에서 지면 @p outConfig 는 그대로다.
         */
        template <typename T>
        [[nodiscard]] static bool readConfigJSON( T& outConfig, string_view jsonString, const utf8* pSourceLabel )
        {
            return StagedRead::into( outConfig, [jsonString, pSourceLabel]( T& staged )
            {
                if ( readConfigJSON( &staged, *T::StaticType(), jsonString, pSourceLabel ) == false )
                    return false;
                if constexpr ( HasConfigValidate<T>::value )
                    return reportConfigValidation( &staged, &ConfigSubsystem::callValidate<T>, pSourceLabel );
                else
                    return true;
            } );
        }

        /**
         * @brief 설정 JSON 의 키 가운데 값이 타입의 기본값과 같은 것을 모읍니다(구조체 필드는 안으로 들어가 `_window._width` 처럼 표기). 읽지 못하는 JSON 이면 false 입니다.
         * @details 설정 파일에는 기본값과 다른 값만 적는다(언리얼 `Default*.ini` 와 같다). 기본값을 다시 적은 줄은 코드의 기본값을 바꿔도
         *          따라가지 않는 옛 값이 된다. 두 값은 같은 직렬화기로 다시 써서 비교하므로 숫자와 색 표기 차이는 같다고 본다.
         */
        template <typename T>
        [[nodiscard]] static bool collectDefaultEchoKeys( string_view jsonString, vector<string>& outListKey )
        {
            T loaded{};
            if ( readConfigJSON( loaded, jsonString, "default echo check" ) == false )
                return false;
            const T defaultValue{};
            return collectEqualKeys( &loaded, &defaultValue, *T::StaticType(), jsonString, outListKey );
        }

        /** @brief @p jsonString 의 키마다 두 인스턴스의 그 필드가 같은 JSON 으로 쓰이면 @p outListKey 에 담습니다(`collectDefaultEchoKeys` 의 본체). */
        [[nodiscard]] static bool collectEqualKeys( const void* pLeft, const void* pRight, const TypeInfo& typeInfo, string_view jsonString, vector<string>& outListKey );

    private:
        /** @brief 형식 없는 검사 함수 자리(`validateConfig` · `reportConfigValidation`)에 넘길 @p T 의 `validate` 입니다. */
        template <typename T>
        static void callValidate( const void* pConfig, ValidationContext& context )
        {
            static_cast<const T*>( pConfig )->validate( context );
        }

        /**
         * @brief 설정 파일 @p path 를 `_base` 사슬까지 합쳐 읽습니다(`readConfigAt`, `readConfigText`). @p pSection 이 있으면 합친 글의 맨 위 키 값만 JSON 글로 돌려줍니다.
         * @return 파일 · 섹션이 없으면 `NotFound`(로그 없음), 읽거나 바탕을 합치지 못하면 `ExternalFailure`, JSON 이 아니거나 섹션이 객체가 아니면 `InvalidArgument` 입니다. 오류 대상은 @p pPathLabel 이다.
         */
        [[nodiscard]] static expected<string> readSectionText( const DiskPath& path, const utf8* pPathLabel, const utf8* pSection );
        /**
         * @brief @p source 의 층(바탕 → 덮어쓰기 → 품질 단계)을 합친 글을 @p outJSON 에 씁니다. @p outLabel 은 오류 표시용 출처입니다.
         * @return 디스크 바탕이 없으면 `Missing`(로그 없음), 읽거나 합치지 못하면 `Invalid`(오류를 남겼다)입니다. 구운 출처는 `Missing` 이 없다.
         */
        [[nodiscard]] static ReadResult readSourceText( const ConfigSource& source, string& outJSON, string& outLabel );
        /** @brief 품질 단계 표 경로입니다. 단계 이름이 비면 층이 없어 빈 경로입니다. */
        [[nodiscard]] static AbsolutePath resolveQualityPath( const string& qualityPath, const string& qualityTier )
        {
            return qualityTier.empty() ? AbsolutePath{} : resolveConfigPath( qualityPath );
        }

        /** @brief 파일에서 읽은 설정 하나의 경로와 다시 읽는 함수입니다. */
        struct HotReloadKind
        {
            using ReloadFunc = bool ( * )( ConfigSubsystem& manager, const HotReloadKind& source );

            AbsolutePath  _resolvedPath;
            AbsolutePath  _resolvedOverridePath; ///< 덮어쓰기 파일(비면 층이 없다). 지금 없어도 생기면 다시 읽기가 합친다
            AbsolutePath  _resolvedQualityPath;  ///< 품질 단계 표 파일(비면 층이 없다)
            string        _qualityTier;          ///< 고른 품질 단계 이름(비면 층이 없다)
            hashed_string _typeName;             ///< 리플렉션 타입 이름(`EngineConfig`)
            ReloadFunc    _pReload{ nullptr };   ///< 배포 빌드는 늘 nullptr(`SW_DEV_ONLY_FUNCTION`)
        };

        /**
         * @brief 바탕 파일을 읽고(맨 위 `_base` 가 있으면 바탕 사슬 위에 덮는다, `PlatformConfigOverride::applyBaseFile`) 덮어쓰기 파일(@p resolvedOverridePath, 비었거나 없으면 건너뛴다), 그 위에 품질 단계(@p qualityTier, 비면 건너뛴다)를 덮은 글을 @p outJSON 에 씁니다.
         *        @p outLabel 은 오류 표시용 출처입니다.
         * @return 바탕이 없으면 `Missing`(로그 없음), 어느 쪽이든 읽지 못했거나 합치지 못했거나 단계를 골랐는데 표가 없으면 `Failed`(오류를 남겼다)입니다.
         */
        [[nodiscard]] static ReadResult readLayeredFile( const AbsolutePath& resolvedPath, const AbsolutePath& resolvedOverridePath, const AbsolutePath& resolvedQualityPath,
                                                         const string& qualityTier, string& outJSON, string& outLabel );
        /** @brief `PlatformConfigOverride::apply` 를 부릅니다(헤더가 그 형식을 모르게 둔다). */
        [[nodiscard]] static bool applyOverride( const string& baseJSON, const utf8* pOverrideJSON, const utf8* pOverrideLabel, string& outJSON );
        /** @brief `RenderQualityOverride::apply` 를 부릅니다(헤더가 그 형식을 모르게 둔다). */
        [[nodiscard]] static bool applyQualityTier( const string& baseJSON, const string& tiersJSON, const string& qualityTier, const utf8* pLabel, string& outJSON );

        /** @brief T 를 @p source 의 바탕(+ 덮어쓰기) 파일에서 새로 읽어 테이블의 객체에 값으로 덮어씁니다. */
        template <typename T>
        [[nodiscard]] static bool reloadFromSource( ConfigSubsystem& manager, const HotReloadKind& source )
        {
            T* pExisting = manager.getConfig<T>();
            if ( pExisting == nullptr )
                return false;
            string jsonString;
            string label;
            // 깨진 JSON 은 바탕 합치기(`readConfigText`)에서도, 엄격 읽기에서도 걸린다. 어느 단계에서 지든 이전 값을 지킨다는 같은 경고를 낸다.
            unique_ptr<T> reloaded = make_unique<T>();
            if ( readLayeredFile( source._resolvedPath, source._resolvedOverridePath, source._resolvedQualityPath, source._qualityTier, jsonString, label ) != ReadResult::Read ||
                 readConfigJSON( *reloaded, jsonString, label.c_str() ) == false )
            {
                SW_LOG_WARNING_ID( "Config.ReloadInvalid", "Config reload: %# could not be read or is not valid - keeping the previous values", source._resolvedPath.c_str() );
                return false;
            }
            if ( manager.overwriteLoaded( *pExisting, *reloaded ) == false )
                return false;
            SW_LOG_INFO_ID( "ConfigSubsystem.ConfigReloaded", "Config reloaded from %#", label.c_str() );
            manager._onConfigReloaded.broadcast( T::StaticType()->_fullyQualifiedName );
            return true;
        }

        /**
         * @brief 설정 타입 하나를 가리키는 테이블의 키입니다.
         * @details `hashed_string` 의 intern 인덱스라 충돌이 없다(해시와 달리). 그리고 T 에서
         *          만드므로, 테이블에 담긴 것이 T 가 아닌 일은 생기지 않는다. 아래 `static_cast` 가
         *          안전한 이유가 여기 있다.
         */
        template <typename T>
        static uint32 getConfigKey()
        {
            return T::StaticType()->_fullyQualifiedName.getIndex();
        }

        /**
         * @brief 아직 표에 올리지 않은 호스트 설정(`EngineConfig` · `GameConfig`)의 자리입니다. 그 타입이 아니면 nullptr 입니다.
         * @details 첫 읽기가 끝나면 자리의 객체가 표(`_mapConfig`)로 옮겨가 자리는 비지만, 객체의 주소는 그대로다.
         */
        unique_ptr<IConfig>* findHostSlot( const TypeInfo& type );
        /**
         * @brief 표에 있는 설정 @p existing 을 새로 읽은 @p reloaded 로 덮습니다(이미 읽은 설정을 덮는 길은 모두 여기를 지난다). 엔진 설정은 `overwriteEngineConfig` 로 갑니다.
         * @return 덮었으면 true, 엔진 설정을 처음 읽은 스레드 밖에서 덮으려 했으면(오류를 남겼다) false
         */
        template <typename T>
        [[nodiscard]] bool overwriteLoaded( T& existing, T& reloaded )
        {
            if constexpr ( std::is_same_v<T, EngineConfig> )
            {
                return overwriteEngineConfig( existing, reloaded );
            }
            else
            {
                waitWriteFence();
                existing = std::move( reloaded );
                return true;
            }
        }
        /**
         * @brief 다시 읽은 엔진 설정에서 `_render` 만 덮습니다. 다른 칸이 바뀌었으면 다시 시작해야 반영된다고 경고합니다(`Config.ReloadNeedsRestart`).
         * @details `_render` 밖 칸(목록 · 문자열 · 맵)은 워커 · 에셋 로더가 울타리 없이 읽는다. 통째로 덮으면 읽는 중인 버퍼가 풀린다(언리얼 `ConfigRestartRequired` 와 같은 자리).
         */
        [[nodiscard]] bool overwriteEngineConfig( EngineConfig& existing, EngineConfig& reloaded );
        /**
         * @brief 엔진 설정의 `_render` 를 울타리 뒤에 @p render 로 바꿉니다. 처음 읽은 스레드(`loadEngineConfig`)가 아니면 오류를 남기고 false 입니다(모든 구성).
         * @details 울타리는 렌더 스레드만 기다린다. 다른 스레드가 덮으면 게임 스레드의 읽기와 겹친다.
         */
        [[nodiscard]] bool overwriteEngineRender( EngineConfig& existing, RenderSettings&& render );
        /** @brief 걸린 울타리(`setWriteFence`)를 부릅니다 — 이미 읽은 설정 객체를 덮기 직전에만. */
        void waitWriteFence() const
        {
            if ( _writeFence.isBound() )
                _writeFence();
        }
        /** @brief `gv_renderQuality` 의 변경 훅 — `applyRenderQuality` 를 부릅니다. */
        void onRenderQualityChanged( GlobalVariableInfo* pInfo );

    private:
        unordered_map<uint32, unique_ptr<IConfig>> _mapConfig;
        unique_ptr<IConfig>                        _pEngineSlot;               ///< 호스트 엔진 설정의 객체 - 읽기 전까지 여기 있고 읽은 뒤 `_mapConfig` 가 쥔다
        unique_ptr<IConfig>                        _pGameSlot;                 ///< 호스트 게임 프리셋의 객체 - `_pEngineSlot` 과 같다
        EngineConfig*                              _pHostEngineConfig;         ///< `_pEngineSlot` 의 객체 주소 - 표를 옮겨도 같다
        GameConfig*                                _pHostGameConfig;           ///< `_pGameSlot` 의 객체 주소
        unordered_map<uint32, HotReloadKind>       _mapSource;                 ///< 파일에서 읽은 설정에서 경로와 다시 읽는 함수로 가는 맵이다
        unique_ptr<ConfigSource>                   _pEngineSource;             ///< 엔진 설정을 읽은 출처(`loadEngineConfig`) — 품질 단계만 바꿔 다시 읽는다
        optional<uint64>                           _engineLoadThread;          ///< `loadEngineConfig` 를 부른 스레드의 해시 — 엔진 설정은 같은 스레드에서만 덮는다(`overwriteEngineRender`)
        Subscription                               _renderQualitySubscription; ///< `gv_renderQuality` 변경 훅의 구독(기동 범위에서만 건다)
        ConfigReloadedDelegate                     _onConfigReloaded;
        ConfigWriteFenceDelegate                   _writeFence; ///< 덮기 전 울타리(`setWriteFence`) — 없으면(테스트 · 렌더 없는 호스트) 바로 덮는다
    };

} // namespace sw
