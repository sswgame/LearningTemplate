/**
 * @file ConfigSubsystem.h
 * @brief 엔진이 소유하는 호스트 설정(`EngineConfig` · `GameConfig`)의 값과 출처입니다. Content/ 팩 에셋이 아니므로 AssetManager 와 분리합니다.
 * @note 다른 설정(서버 · 온라인 · 팩 · 에디터 · 개발 정책)은 `ConfigReader` 로 읽어 쓰는 쪽이 값으로 가진다. 모듈이 정의한 형식을 엔진이 쥐면 모듈이 내려간 뒤 그 소멸자를 부르게 된다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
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

#include "Foundation/Reflection/ReflectionMacros.h"

#include <tuple>
#include <utility>

namespace sw
{
    enum class ReloadResult : uint8; // 선언에만 쓴다(`reloadConfigFile`) — 값을 보는 쪽이 `ReloadResult.h` 를 포함한다

    struct EngineConfig;
    struct GameConfig;
    struct GlobalVariableInfo;
    struct RenderSettings;

    /** @brief 설정 하나를 파일에서 다시 읽었다는 알림입니다. 인자는 설정 타입의 이름(`T::StaticType()->_fullyQualifiedName`)입니다. */
    using ConfigReloadedDelegate = MulticastDelegate<void( const hashed_string& configTypeName )>;
    /** @brief 이미 읽은 설정 객체를 제자리에서 덮기 직전에 부르는 울타리입니다 — 그 값을 읽는 다른 스레드(렌더 스레드)가 받은 일을 끝낼 때까지 기다린다. */
    using ConfigWriteFenceDelegate = Delegate<void()>;

    /**
     * @brief 호스트 설정 하나를 어디서 읽는지와 그 층을 합치는 규칙입니다. `makeFromDisk`(파일 경로)와 `makeFromBaked`(configure 때 베이크한 JSON) 두 값뿐입니다.
     * @details 출처를 호출 서명에 둔다. "디스크에 없으면 베이크한 JSON" 같은 연결은 만들 수 없다 — 부르는 쪽(빌드 구성)이 하나를 고른다.
     *          층은 바탕 → 플랫폼 덮어쓰기(`PlatformConfigOverride`) → 품질 단계(`RenderQualityOverride`) 순으로 선다(언리얼 스케일러빌리티 그룹이 플랫폼 ini 뒤에 서는 것과 같다).
     *          층은 모두 같은 출처 종류다 — 디스크 바탕에는 파일, 구운 바탕에는 구운 글이다.
     */
    class SW_API ConfigSource
    {
    public:
        /** @brief 상대 경로는 프로젝트 루트 기준입니다(`ConfigReader::resolveConfigPath`). @param overridePath 바탕 위에 덮을 선택 파일입니다(비면 덮어쓰기 층이 없다). 파일이 없으면 바탕만 읽는다. */
        [[nodiscard]] static ConfigSource makeFromDisk( string_view path, string_view overridePath = {} );
        /**
         * @param pJSON 구운 바탕 글입니다. nullptr 이면 멈춘다 — 출처 종류를 글 포인터로 가르면 널이 조용히 경로 빈 디스크 출처가 된다.
         * @param pOverrideJSON 바탕 위에 덮을 구운 글입니다(nullptr 이면 덮어쓰기 층이 없다).
         */
        [[nodiscard]] static ConfigSource makeFromBaked( const utf8* pJSON, const utf8* pOverrideJSON = nullptr );

        /**
         * @brief 품질 단계 층을 더한 사본입니다. @p tiers 는 디스크 출처면 단계 표 파일 경로, 구운 출처면 구운 단계 표 글입니다. @p tierName 이 비면 층이 없다(바탕 그대로).
         * @details 단계 이름이 있으면 표는 필수다 — 표가 없거나 그 단계가 없으면 로드 오류다(고른 단계가 조용히 무시되지 않게).
         */
        [[nodiscard]] ConfigSource withRenderQuality( string_view tiers, string_view tierName ) const;
        /** @brief 단계 표는 그대로 두고 고른 단계만 바꾼 사본입니다. */
        [[nodiscard]] ConfigSource withRenderQualityTier( string_view tierName ) const;

        [[nodiscard]] bool isBaked() const { return _bBaked == SW_TRUE; }
        /** @brief 디스크 출처의 바탕 파일입니다. 구운 출처면 빈 경로다. */
        [[nodiscard]] const AbsolutePath& getPath() const { return _base._path; }
        /** @brief 고른 품질 단계 이름입니다. 비면 품질 단계 층이 없다. */
        [[nodiscard]] const string& getRenderQualityTier() const { return _qualityTier; }
        /** @brief 디스크 출처의 층(바탕 · 덮어쓰기 · 품질 단계 표) 하나가 @p path 파일이면 true 입니다. 덮어쓰기 파일은 지금 없어도 생기면 합쳐지므로 센다. */
        [[nodiscard]] bool usesFile( string_view path ) const;

        /**
         * @brief 층을 합친 글을 새 @p T 에 엄격하게 읽습니다(`ConfigReader::readConfigJSON`). 없거나 틀리면 까닭을 오류로 남기고 nullptr 입니다.
         * @details 파일이 없는 것도 오류다(경로와 함께 남긴다). 베이크한 JSON · `T{}` 로 조용히 대신하지 않는다 — 고친 값이 무시되거나 틀린 상태로 서는 것을 아무도 모른다.
         */
        template <typename T>
        [[nodiscard]] unique_ptr<T> read() const
        {
            string jsonString;
            string label;
            if ( readText( T::StaticType()->_fullyQualifiedName, jsonString, label ) == false )
                return nullptr;
            unique_ptr<T> pConfig = make_unique<T>();
            if ( ConfigReader::readConfigJSON( *pConfig, jsonString, label.c_str() ) == false )
                return nullptr;
            SW_LOG_INFO_ID( "ConfigSubsystem.ConfigLoadedSuccessfully", "Config loaded successfully from %#", label.c_str() );
            return pConfig;
        }

    private:
        /** @brief 층 하나의 자리입니다. 디스크 출처는 `_path`, 구운 출처는 `_text` 를 쓴다. */
        struct Layer
        {
            AbsolutePath _path;
            string       _text;
            string       _label; ///< 오류 · 로그에 적을 출처(파일 경로 또는 구운 층 이름)
        };

        explicit ConfigSource( bool bBaked );

        /** @brief 이 출처 종류의 층입니다. @p location 은 디스크 출처면 파일 경로, 구운 출처면 글이다. */
        [[nodiscard]] Layer makeLayer( string_view location, const utf8* pBakedLabel ) const;
        /** @brief 층 하나의 글입니다. 구운 층은 늘 `Read` 다. */
        [[nodiscard]] ReadResult readLayer( const Layer& layer, string& outText ) const;
        /** @brief 층(바탕 → 덮어쓰기 → 품질 단계)을 합친 글을 @p outJSON 에, 합친 층을 모두 적은 출처를 @p outLabel 에 씁니다. 없거나 합치지 못하면 까닭을 오류로 남기고 false 입니다. */
        [[nodiscard]] bool readText( const hashed_string& typeName, string& outJSON, string& outLabel ) const;

    private:
        uint8           _bBaked : 1; ///< `makeFromBaked` 로 만들었다(글이 비었는지로 가르지 않는다)
        Layer           _base;
        optional<Layer> _override;
        Layer           _qualityTiers; ///< 품질 단계 표. 단계를 골랐을 때만 읽는다
        string          _qualityTier;
    };

    /**
     * @class ConfigSubsystem
     * @brief 엔진이 소유하는 호스트 설정마다 값과 출처를 하나씩 듭니다. 파일에서 읽은 설정은 실행 중에 다시 읽을 수 있습니다(`reloadConfigFile`. 에디터의 설정 파일 감시가 부릅니다).
     * @details 서비스 표(`engine::EngineScopeUtil::getSubsystem<EngineConfig>()`)가 기동 초기화 전에 주소를 묶어야 해서 값은 처음부터 있고(`getHostConfig`), 읽으면 그 자리에 담긴다.
     *          다시 읽기도 제자리라 주소는 이 서브시스템이 사는 동안 바뀌지 않는다. 정적 사본을 두지 않으므로 이 서브시스템이 둘이면 설정도 둘이다.
     *          호스트 설정을 더하는 곳은 `_hostConfigs` 하나다. 기동 읽기 · 다시 읽기 · 범위 노출은 그 목록을 돈다. 출처(`makeHostSource<T>`)를 짓지 않은 형식은 링크되지 않는다.
     */
    REFLECT( DevReflect )
    class SW_API ConfigSubsystem : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 파일에서 읽은 설정 하나입니다(`collectFileSources`). */
        struct FileSource
        {
            hashed_string _typeName; ///< 리플렉션 타입 이름(`EngineConfig`)
            AbsolutePath  _path;     ///< 바탕 파일. 덮어쓰기 · 품질 단계 표는 넣지 않는다 — 합친 값을 쓸 자리가 없다
        };

        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "Config", MemoryTag::EngineMisc );
        SW_SUBSYSTEM_SLOT( ConfigSubsystem, Optional, HostOnly ); // 에디터의 설정 감시 · 프로젝트 설정 창이 찾는다(게임 모듈은 볼 이유가 없다)
        ConfigSubsystem();
        ~ConfigSubsystem() override;
        ConfigSubsystem( const ConfigSubsystem& )            = delete;
        ConfigSubsystem& operator=( const ConfigSubsystem& ) = delete;

        /**
         * @brief 기동 순서의 자리 — 프로젝트 루트를 기준으로 호스트 설정을 모두 읽습니다.
         * @details 틀린 설정 파일은 실패다(키 이름은 이미 오류로 남았다) — 기본값으로 뜨면 고친 값이 무시된 것을 아무도 모른다. Dev 는 빌드의 게임(`GameSelection`)
         *          파일만 읽는다. 배포 구성은 생성된 JSON 을 읽으며, 그것이 역직렬화되지 않으면(정적 링크에서 리플렉션 등록기가 빠졌다) 실패로 드러낸다.
         */
        SubsystemInitResult initializeSubsystem() override;
        /** @brief 품질 단계 변수(`gv_renderQuality`)에 건 훅을 뗍니다. */
        void shutdownSubsystem() override;

        /** @brief 호스트 설정 @p T 를 돌려줍니다. 아직 읽지 않았으면 nullptr 입니다. */
        template <typename T>
        [[nodiscard]] T* getConfig() const
        {
            const HostConfig<T>& host = std::get<HostConfig<T>>( _hostConfigs );
            return host._source.has_value() ? host._pValue.get() : nullptr;
        }
        /** @brief 호스트가 서비스 표에 걸 설정 @p T 의 자리입니다. 읽기 전에는 빈 형식(0)이라 주소만 쓴다. */
        template <typename T>
        [[nodiscard]] T& getHostConfig() const
        {
            return *std::get<HostConfig<T>>( _hostConfigs )._pValue;
        }
        /** @brief 호스트 설정마다 그 자리(`getHostConfig`)를 @p func 에 넘깁니다. */
        template <typename Func>
        void forEachHostConfig( Func&& func ) const
        {
            std::apply( [&func]( const auto&... host )
            { ( func( *host._pValue ), ... ); }, _hostConfigs );
        }

        /**
         * @brief 호스트 설정 하나를 @p source 에서 읽고 그 출처를 기억합니다. 없거나 틀리면(오류를 남겼다) nullptr 이고 이전 값은 그대로입니다. 부르는 쪽이 기동을 멈춥니다.
         * @details 이미 읽은 설정이면 다시 읽기와 같은 규칙으로 제자리에서 덮는다(알림은 없다).
         */
        template <typename T>
        [[nodiscard]] T* loadHostConfig( const ConfigSource& source )
        {
            HostConfig<T>&      host    = std::get<HostConfig<T>>( _hostConfigs );
            const unique_ptr<T> pLoaded = source.read<T>();
            if ( pLoaded == nullptr )
                return nullptr;
            if ( host._source.has_value() == false )
                *host._pValue = std::move( *pLoaded ); // 읽기 전 값은 아무도 읽지 않는다 — 울타리가 없다
            else if ( overwrite( *host._pValue, std::move( *pLoaded ) ) == false )
                return nullptr;
            host._source = source;
            return host._pValue.get();
        }

        /**
         * @brief 출처(바탕 · 덮어쓰기 · 품질 단계 표 파일)가 @p changedPath 에 기대는 설정을 제자리에서 다시 읽고 `onConfigReloaded` 를 알립니다.
         * @details 설정 객체는 바꾸지 않고 값만 덮어쓴다(엔진 설정은 `_render` 만). 기동 때 받아 둔 포인터(`Engine::_pEngineConfig`)가 그대로 유효하다. JSON 이
         *          깨졌으면 경고를 남기고 이전 값을 그대로 둔다. 경로는 `PathUtil::isSameDiskPath` 로 비교한다. 구운 출처는 파일이 없어 다시 읽지 않는다.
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
         * @brief 파일에서 읽은 설정의 목록입니다. 편집기의 프로젝트 설정 창이 이것으로 페이지를 만든다.
         * @details 읽힌 설정이 곧 고칠 수 있는 설정이다(언리얼 Project Settings 가 로드된 설정 객체에서 페이지를 만드는 것과 같다).
         */
        [[nodiscard]] vector<FileSource> collectFileSources() const;

    private:
        /** @brief 호스트 설정 하나의 값과 출처입니다. */
        template <typename T>
        struct HostConfig
        {
            unique_ptr<T>          _pValue; ///< 늘 있다 - 서비스 표가 읽기 전에 주소를 묶는다
            optional<ConfigSource> _source; ///< 읽은 출처. 비었으면 아직 읽지 않았다
        };

        /** @brief 기동 때 호스트 설정 @p T 를 읽을 출처입니다. 형식마다 .cpp 에 특수화 하나를 둔다. */
        template <typename T>
        [[nodiscard]] static ConfigSource makeHostSource();

        /** @brief 이미 읽은 설정 @p host 를 그 출처에서 다시 읽고 알립니다. */
        template <typename T>
        [[nodiscard]] ReloadResult reloadHostConfig( HostConfig<T>& host );
        /** @brief 이미 읽은 설정 @p existing 을 울타리 뒤에 @p loaded 로 덮습니다. 엔진 설정은 아래 오버로드가 `_render` 만 덮는다. @return 덮을 수 없는 스레드면 false(`tryBeginOverwrite`) */
        template <typename T>
        [[nodiscard]] bool overwrite( T& existing, T&& loaded )
        {
            if ( tryBeginOverwrite() == false )
                return false;
            existing = std::forward<T>( loaded );
            return true;
        }
        /**
         * @brief 다시 읽은 엔진 설정에서 `_render` 만 덮습니다. 다른 칸이 바뀌었으면 다시 시작해야 반영된다고 경고합니다(`Config.ReloadNeedsRestart`).
         * @details `_render` 밖 칸(목록 · 문자열 · 맵)은 워커 · 에셋 로더가 울타리 없이 읽는다. 통째로 덮으면 읽는 중인 버퍼가 풀린다(언리얼 `ConfigRestartRequired` 와 같은 자리).
         */
        [[nodiscard]] bool overwrite( EngineConfig& existing, EngineConfig&& loaded );
        /**
         * @brief 이미 읽은 설정을 덮어도 되는지 보고 걸린 울타리(`setWriteFence`)를 기다립니다. 이 서브시스템을 만든 스레드가 아니면 오류를 남기고 false 입니다(모든 구성).
         * @details 울타리는 렌더 스레드만 기다린다. 다른 스레드가 덮으면 게임 스레드의 읽기와 겹친다.
         */
        [[nodiscard]] bool tryBeginOverwrite() const;

        /** @brief `gv_renderQuality` 의 변경 훅 — `applyRenderQuality` 를 부릅니다. */
        void onRenderQualityChanged( GlobalVariableInfo* pInfo );
        /**
         * @brief 품질 단계를 @p tierName 으로 바꿔 엔진 설정의 `_render` 만 제자리에서 덮고 `onConfigReloaded` 를 알립니다(언리얼 `ScalabilityQuality` 즉시 적용 자리).
         * @details 사용자 옵션 `graphics.renderQuality` 가 `gv_renderQuality` 를 바꾸면 이것이 불린다(기동 때 저장값 적용 포함). 같은 단계면 아무것도 하지 않는다.
         *          단계 층은 형식상 `_render` 밖을 못 바꾸므로 다른 칸은 그대로 둔다(디스크에서 바뀐 다른 칸은 파일 다시 읽기가 맡는다).
         *          읽지 못하면(없는 단계 · 모르는 키 — 오류를 남겼다) 이전 값과 이전 단계를 그대로 둔다. 파일 다시 읽기도 새 단계로 합친다.
         * @return 반영했거나 이미 그 단계면 true, 엔진 설정을 읽기 전이거나 읽지 못했거나 덮을 수 없는 스레드면 false 입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool applyRenderQuality( const string& tierName );

    private:
        std::tuple<HostConfig<EngineConfig>, HostConfig<GameConfig>> _hostConfigs; ///< 호스트 설정의 목록 — 하나를 더하는 곳은 여기다
        uint64                                                       _writeThread; ///< 이 서브시스템을 만든 스레드의 번호. 읽은 설정은 이 스레드에서만 덮는다
        ConfigReloadedDelegate                                       _onConfigReloaded;
        ConfigWriteFenceDelegate                                     _writeFence; ///< 덮기 전 울타리(`setWriteFence`) — 없으면(테스트 · 렌더 없는 호스트) 바로 덮는다
    };
} // namespace sw
