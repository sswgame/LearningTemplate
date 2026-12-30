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
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/System/Config/ConfigReader.h"

#include "Foundation/Reflection/ReflectionFwd.h"
#include "Foundation/Reflection/ReflectionMacros.h"

#include <type_traits>
#include <utility>

namespace sw
{
    enum class ReloadResult : uint8; // 선언에만 쓴다(`reloadConfigFile`) — 값을 보는 쪽이 `ReloadResult.h` 를 포함한다

    struct GlobalVariableInfo;
    struct IConfig;

    /** @brief 설정 하나를 파일에서 다시 읽었다는 알림입니다. 인자는 설정 타입의 이름(`T::StaticType()->_fullyQualifiedName`)입니다. */
    using ConfigReloadedDelegate = MulticastDelegate<void( const hashed_string& configTypeName )>;
    /** @brief 이미 읽은 설정 객체를 제자리에서 덮기 직전에 부르는 울타리입니다 — 그 값을 읽는 다른 스레드(렌더 스레드)가 받은 일을 끝낼 때까지 기다린다. */
    using ConfigWriteFenceDelegate = Delegate<void()>;

    /**
     * @brief 호스트 설정 하나를 어디서 읽는지입니다. `makeFromDisk`(파일 경로)와 `makeFromBaked`(configure 때 베이크한 JSON) 두 값뿐입니다.
     * @details 출처를 호출 서명에 둔다. "디스크에 없으면 베이크한 JSON" 같은 연결은 만들 수 없다 — 부르는 쪽(빌드 구성)이 하나를 고른다.
     *          덮어쓰기 층(`PlatformConfigOverride`)은 같은 출처 종류 안에서만 붙는다 — 디스크 바탕에는 디스크 덮어쓰기 파일(없어도 된다), 구운 바탕에는 구운 덮어쓰기 글(없으면 nullptr).
     *          품질 단계 층(`RenderQualityOverride`, `withRenderQuality`)은 그 위에 선다 — 순서는 바탕 → 플랫폼 → 품질 단계다(언리얼 스케일러빌리티 그룹이 플랫폼 ini 뒤에 서는 것과 같다).
     */
    class ConfigSource
    {
    public:
        /** @param overridePath 바탕 위에 덮을 선택 파일입니다(비면 덮어쓰기 층이 없다). 파일이 없으면 바탕만 읽는다. */
        [[nodiscard]] static ConfigSource makeFromDisk( string path, string overridePath = string() )
        {
            return ConfigSource( false, std::move( path ), std::move( overridePath ), nullptr, nullptr );
        }
        /**
         * @param pJSON 구운 바탕 글입니다. nullptr 이면 멈춘다 — 출처 종류를 글 포인터로 가르면 널이 조용히 경로 빈 디스크 출처가 된다.
         * @param pOverrideJSON 바탕 위에 덮을 구운 글입니다(nullptr 이면 덮어쓰기 층이 없다).
         */
        [[nodiscard]] static ConfigSource makeFromBaked( const utf8* pJSON, const utf8* pOverrideJSON = nullptr )
        {
            if ( pJSON == nullptr )
                FatalFormat::reportFatalError( "ConfigSource::makeFromBaked got no baked JSON (the generated constant is missing)" );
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
        uint8       _bBaked : 1; ///< `makeFromBaked` 로 만들었다(글 포인터로 가르지 않는다)
        string      _path;
        string      _overridePath;
        const utf8* _pBakedJSON;
        const utf8* _pBakedOverrideJSON;
        string      _qualityTiers;
        string      _qualityTier;
    };

    struct EngineConfig;
    struct GameConfig;
    struct RenderSettings;

    /**
     * @class ConfigSubsystem
     * @brief 호스트 설정(EngineConfig, GameConfig 등)의 테이블입니다. 파일에서 읽은 설정은 그 경로를 기억해 실행 중에 다시 읽을 수 있습니다
     *        (`reloadConfigFile`. 에디터의 설정 파일 감시가 부릅니다).
     * @details 호스트 설정 둘(`EngineConfig` · `GameConfig`)의 소유자는 이 표다. 서비스 표(`engine::EngineScopeUtil::getSubsystem<EngineConfig>()`)가 기동 초기화 전에 주소를
     *          묶어야 해서, 값이 읽히기 전부터 자리(`getHostEngineConfig` · `getHostGameConfig`)가 있고 읽으면 그 자리에 담긴다 — 다시 읽기도 제자리라
     *          주소는 이 표가 사는 동안 바뀌지 않는다. 정적 사본(`setActive`)을 따로 두지 않으므로 표가 둘이면 설정도 둘이다.
     */
    REFLECT( DevReflect )
    class SW_API ConfigSubsystem : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "Config", MemoryTag::EngineMisc );
        SW_SUBSYSTEM_SLOT( ConfigSubsystem, Optional, HostOnly ); // 에디터의 설정 감시 · 프로젝트 설정 창이 찾는다(게임 모듈은 볼 이유가 없다)
        ConfigSubsystem();
        ~ConfigSubsystem() override;
        ConfigSubsystem( const ConfigSubsystem& )            = delete;
        ConfigSubsystem& operator=( const ConfigSubsystem& ) = delete;
        /**
         * @brief 호스트가 서비스 표에 걸 엔진 설정의 자리입니다(`engine::EngineScopeUtil::getSubsystem<EngineConfig>()` 가 이것을 돌려준다).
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
        void shutdownSubsystem() override;

        /**
         * @brief 파일에서 읽은 설정 중 경로(바탕 · 덮어쓰기 · 품질 단계 표 파일)가 @p changedPath 인 것을 제자리에서 다시 읽고 `onConfigReloaded` 를 알립니다.
         * @details 설정 객체는 바꾸지 않고 값만 덮어쓴다(엔진 설정은 `_render` 만, `overwriteEngineConfig`). 기동 때 받아 둔 포인터(`Engine::_pEngineConfig`)가 그대로 유효하다. JSON 이
         *          깨졌으면 경고를 남기고 이전 값을 그대로 둔다. 경로는 `PathUtil::isSameDiskPath` 로 비교한다.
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
        /**
         * @brief 파일에서 읽은 설정마다 (리플렉션 타입 이름, 찾은 경로)를 넘깁니다. 순서는 정하지 않는다.
         * @details 편집기의 프로젝트 설정 창이 이것으로 페이지를 만든다 — 읽힌 설정이 곧 고칠 수 있는 설정이다(언리얼 Project Settings 가 로드된 설정 객체에서 페이지를 만드는 것과 같다).
         */
        template <typename Func>
        void forEachFileSource( Func&& func ) const
        {
            for ( [[maybe_unused]] const auto& [key, source] : _mapSource )
            {
                func( source._typeName, string_view( source._resolvedPath.str() ) );
            }
        }

        // 엔진은 `engine::EngineScopeUtil::findSubsystem<ConfigSubsystem>()`, 에디터는 호스트 노출 칸(`HostOnly`)으로 걸린 것을 `editor::EditorSubsystem::findSubsystem<ConfigSubsystem>()` 로 찾는다.

        /**
         * @brief 필수 호스트 설정 하나를 @p source 에서 읽어 등록하고 포인터를 반환합니다. 없거나 틀리면 nullptr 이고, 부르는 쪽이 기동을 멈춥니다.
         * @details 파일이 없는 것도 오류다(경로와 함께 남긴다). 베이크한 JSON · `T{}` 로 조용히 대신하지 않는다 — 고친 값이 무시되거나 틀린 상태로 서는 것을 아무도 모른다.
         *          틀린 파일(모르는 키, 읽지 못한 값, 범위 밖)의 오류는 키 이름과 함께 이미 남았다. 출처는 빌드 구성이 고른다(Shipping 은 `makeFromBaked`, 그 밖은 `makeFromDisk`).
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

    private:
        /**
         * @brief @p source 의 층(바탕 → 덮어쓰기 → 품질 단계)을 합친 글을 @p outJSON 에 씁니다. @p outLabel 은 오류 표시용 출처입니다.
         * @return 디스크 바탕이 없으면 `Missing`(로그 없음), 읽거나 합치지 못하면 `Invalid`(오류를 남겼다)입니다. 구운 출처는 `Missing` 이 없다.
         */
        [[nodiscard]] static ReadResult readSourceText( const ConfigSource& source, string& outJSON, string& outLabel );
        /** @brief 품질 단계 표 경로입니다. 단계 이름이 비면 층이 없어 빈 경로입니다. */
        [[nodiscard]] static AbsolutePath resolveQualityPath( const string& qualityPath, const string& qualityTier )
        {
            return qualityTier.empty() ? AbsolutePath{} : ConfigReader::resolveConfigPath( qualityPath );
        }

        /** @brief 파일에서 읽은 설정 하나의 경로와 다시 읽는 함수입니다. */
        struct HotReloadType
        {
            using ReloadFunction = bool ( * )( ConfigSubsystem& manager, const HotReloadType& source );

            AbsolutePath   _resolvedPath;
            AbsolutePath   _resolvedOverridePath; ///< 덮어쓰기 파일(비면 층이 없다). 지금 없어도 생기면 다시 읽기가 합친다
            AbsolutePath   _resolvedQualityPath;  ///< 품질 단계 표 파일(비면 층이 없다)
            string         _qualityTier;          ///< 고른 품질 단계 이름(비면 층이 없다)
            hashed_string  _typeName;             ///< 리플렉션 타입 이름(`EngineConfig`)
            ReloadFunction _pReload{ nullptr };   ///< 배포 빌드는 늘 nullptr(`SW_DEV_ONLY_FUNCTION`)
        };

        /** @brief 디스크 출처의 층 경로를 프로젝트 루트 기준으로 풉니다. 형식 이름 · 다시 읽기 함수는 비어 있다(`loadConfigFile` 이 채운다). */
        [[nodiscard]] static HotReloadType resolveDiskLayers( const string& filePath, const string& overridePath, const string& qualityPath, const string& qualityTier )
        {
            return HotReloadType{ ConfigReader::resolveConfigPath( filePath ), overridePath.empty() ? AbsolutePath{} : ConfigReader::resolveConfigPath( overridePath ), resolveQualityPath( qualityPath, qualityTier ),
                                  qualityTier, hashed_string{}, nullptr };
        }
        /**
         * @brief 바탕 파일을 읽고(맨 위 `_base` 가 있으면 바탕 사슬 위에 덮는다, `PlatformConfigOverride::applyBaseFile`) 덮어쓰기 파일(비었거나 없으면 건너뛴다), 그 위에 품질 단계(비면 건너뛴다)를 덮은 글을 @p outJSON 에 씁니다.
         *        @p outLabel 은 오류 표시용 출처입니다.
         * @return 바탕이 없으면 `Missing`(로그 없음), 어느 쪽이든 읽지 못했거나 합치지 못했거나 단계를 골랐는데 표가 없으면 `Failed`(오류를 남겼다)입니다.
         */
        [[nodiscard]] static ReadResult readLayeredFile( const HotReloadType& layers, string& outJSON, string& outLabel );

        /** @brief T 를 @p source 의 바탕(+ 덮어쓰기) 파일에서 새로 읽어 테이블의 객체에 값으로 덮어씁니다. */
        template <typename T>
        [[nodiscard]] static bool reloadFromSource( ConfigSubsystem& manager, const HotReloadType& source )
        {
            T* pExisting = manager.getConfig<T>();
            if ( pExisting == nullptr )
                return false;
            string jsonString;
            string label;
            // 깨진 JSON 은 바탕 합치기(`readConfigText`)에서도, 엄격 읽기에서도 걸린다. 어느 단계에서 지든 이전 값을 지킨다는 같은 경고를 낸다.
            unique_ptr<T> reloaded = make_unique<T>();
            if ( readLayeredFile( source, jsonString, label ) != ReadResult::Read ||
                 ConfigReader::readConfigJSON( *reloaded, jsonString, label.c_str() ) == false )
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

            HotReloadType    layers = resolveDiskLayers( filePath, overridePath, qualityPath, qualityTier );
            string           jsonString;
            string           label;
            const ReadResult read = readLayeredFile( layers, jsonString, label );
            if ( read != ReadResult::Read )
                return read; // 없으면 Missing, 틀리면 Invalid(이유는 읽기 · 합치기가 오류로 남겼다)
            if ( loadConfigFromDetachedText<T>( jsonString, label.c_str() ) == false )
                return ReadResult::Invalid;
            layers._typeName              = T::StaticType()->_name;
            layers._pReload               = SW_DEV_ONLY_FUNCTION( &ConfigSubsystem::reloadFromSource<T> ); // 배포는 다시 읽지 않는다
            _mapSource[getConfigKey<T>()] = std::move( layers );
            return ReadResult::Read;
        }

        /**
         * @brief 호스트 엔진 설정을 @p source 에서 읽고 그 출처를 기억합니다(`applyRenderQuality` 가 같은 출처에 단계만 바꿔 다시 읽는다). 결과는 `loadHostConfig` 와 같습니다.
         */
        FUNCTION( TestCallable )
        EngineConfig* loadEngineConfig( const ConfigSource& source );
        /**
         * @brief 품질 단계를 @p tierName 으로 바꿔 엔진 설정의 `_render` 만 제자리에서 덮고 `onConfigReloaded` 를 알립니다(언리얼 `ScalabilityQuality` 즉시 적용 자리).
         * @details 사용자 옵션 `graphics.renderQuality` 가 `gv_renderQuality` 를 바꾸면 이것이 불린다(기동 때 저장값 적용 포함). 같은 단계면 아무것도 하지 않는다.
         *          단계 층은 형식상 `_render` 밖을 못 바꾸므로 다른 칸은 그대로 둔다(울타리 없이 읽는 워커가 있다). `loadEngineConfig` 를 부른 스레드가 아니면 모든 구성에서 오류를 남기고 false 다(`Config.EngineConfigWrongThread`).
         *          읽지 못하면(없는 단계 · 모르는 키 — 오류를 남겼다) 이전 값과 이전 단계를 그대로 둔다. 디스크 출처면 파일 다시 읽기도 새 단계로 합친다.
         * @return 반영했거나 이미 그 단계면 true, `loadEngineConfig` 전이거나 읽지 못했으면 false 입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool applyRenderQuality( const string& tierName );

        /**
         * @brief 설정 하나를 JSON 본문에서 엄격하게(`readConfigJSON`) 읽어 등록합니다. 틀리면 테이블을 바꾸지 않습니다.
         * @details 이미 같은 타입이 있으면(호스트 자리 포함) 그 객체에 값으로 덮어쓴다 — 서비스 표가 쥔 주소가 바뀌지 않는다.
         */
        template <typename T>
        [[nodiscard]] bool loadConfigFromDetachedText( const string& jsonString, const utf8* pSourceLabel = "json" )
        {
            static_assert( std::is_base_of_v<IConfig, T>, "T must inherit from IConfig" );

            unique_ptr<T> newConfig = make_unique<T>();
            if ( ConfigReader::readConfigJSON( *newConfig, jsonString, pSourceLabel ) == false )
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
         * @details `makeFromDisk` 는 `loadConfigFile` 과 같다. `makeFromBaked` 는 베이크한 JSON 을 읽으며 없음이 없다(읽으면 `Loaded`, 틀리면 `Invalid`).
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

    private:
        unordered_map<uint32, unique_ptr<IConfig>> _mapConfig;
        unique_ptr<IConfig>                        _pEngineSlot;       ///< 호스트 엔진 설정의 객체 - 읽기 전까지 여기 있고 읽은 뒤 `_mapConfig` 가 쥔다
        unique_ptr<IConfig>                        _pGameSlot;         ///< 호스트 게임 프리셋의 객체 - `_pEngineSlot` 과 같다
        EngineConfig*                              _pHostEngineConfig; ///< `_pEngineSlot` 의 객체 주소 - 표를 옮겨도 같다
        GameConfig*                                _pHostGameConfig;   ///< `_pGameSlot` 의 객체 주소
        PROPERTY( NoSave )
        unordered_map<uint32, HotReloadType> _mapSource;        ///< 파일에서 읽은 설정에서 경로와 다시 읽는 함수로 가는 맵이다
        unique_ptr<ConfigSource>             _pEngineSource;    ///< 엔진 설정을 읽은 출처(`loadEngineConfig`) — 품질 단계만 바꿔 다시 읽는다
        optional<uint64>                     _engineLoadThread; ///< `loadEngineConfig` 를 부른 스레드의 번호 — 엔진 설정은 같은 스레드에서만 덮는다(`overwriteEngineRender`)
        ConfigReloadedDelegate               _onConfigReloaded;
        ConfigWriteFenceDelegate             _writeFence; ///< 덮기 전 울타리(`setWriteFence`) — 없으면(테스트 · 렌더 없는 호스트) 바로 덮는다
    };
} // namespace sw
