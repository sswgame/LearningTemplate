/**
 * @file ModuleCatalog.h
 * @brief 모듈 매니페스트(`<모듈>.module.json`)와 그 해석입니다. 켜짐, 플랫폼, 구성, 의존, 버전, 순환을 보고 로드 순서를 정합니다.
 * @details 상용 엔진에서는 언리얼 플러그인(`.uplugin` 의 버전, 의존 플러그인, 플랫폼 허용 목록, `EnabledByDefault` 와 프로젝트 `.uproject` 의
 *          `Plugins` 켜기/끄기)과 유니티 Package Manager(`package.json` 의 이름, 버전, 의존 버전)가 같은 역할을 한다. 구조는 그 둘을 합친 것이다.
 *          - 모듈마다 소스 폴더에 매니페스트가 하나 있다. 이름(= CMake 타깃), 버전, 종류, 의존(이름과 최소 버전), 플랫폼, 구성(Dev, Shipping),
 *            대상(Client, Server. `_listTarget` 이며 언리얼 모듈 Type 의 ClientOnly, ServerOnly 에 해당한다), 기본 켜짐을 담는다.
 *          - 키트를 나누는 규칙: 한 기능은 최대 세 모듈이다. 공유 `Game_<X>`(`["Client","Server"]`. 메시지, 직렬화, 프로토콜, 클라이언트 쪽 요청, 게임플레이),
 *            서버 전용 `Game_Server_<X>`(`["Server"]`. 인증, 세션 테이블, 저장소, 관리 명령이며 `Game_<X>` 에 의존한다), 필요할 때만 클라이언트 전용 `Game_Client_<X>`(`["Client"]`. UI)이다.
 *            의존은 서버 전용 → 공유 ← 클라이언트 전용 방향만 허용한다.
 *          - 프로젝트(활성 게임 `SWGame.module.json`)가 `_listModuleOverride` 로 모듈을 켜고 끈다.
 *          - 빌드와 App 이 같은 매니페스트와 같은 규칙을 쓴다. 빌드 쪽 해석은 configure 생성기 한 벌(`Scripts/generators/resolve_modules.py`)이고
 *            CMake 는 그 결과로 꺼진 모듈을 빌드하지 않는다. 빌드가 매니페스트를 `Bin/Modules/` 에 복사하면 App 이 그것을 읽어 같은 결과(로드 순서)를 낸다.
 *          - 오류는 조용히 넘기지 않는다. 없는 의존, 꺼진 의존, 낮은 버전, 순환, 모르는 이름, 모르는 키는 해석을 멈추고 무엇이 왜 문제인지 알려 준다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 모듈 종류입니다(CMake 동적 모듈 레지스트리의 종류와 같은 이름 — 매니페스트 `_kind` 의 낱말이 열거자 이름이다). */
    ENUM()
    enum class ModuleKind : uint8
    {
        GameFramework   ENUMERATOR( DisplayName = "GameFramework" ),     ///< 장르 공통 게임플레이 프레임워크(공유 모듈이며 리로드하지 않는다)
        Kit             ENUMERATOR( DisplayName = "Kits" ),              ///< 장르 키트(`Game_*`)
        Game            ENUMERATOR( DisplayName = "Game" ),              ///< 게임 모듈(`SWGame`)이며 프로젝트다
        Editor          ENUMERATOR( DisplayName = "Editor" ),            ///< 에디터 모듈(Dev 전용)
        RHI             ENUMERATOR( DisplayName = "RHI backends" ),      ///< RHI 백엔드(`RHI_*`, Dev 에서만 모듈)
        EditorExtension ENUMERATOR( DisplayName = "Editor extensions" ), ///< 에디터 확장(`Game_EditorPlugin_<이름>`, `SWGameEditor`)이다. Dev 전용이며 `-EnableEditor` 일 때만 로드한다
        DevFeature      ENUMERATOR( DisplayName = "Dev features" ),      ///< 개발 기능 DLL(`DevFeature_<이름>`, `SW_DEV_FEATURE`)이다. Dev 전용이고 핫 리로드하며 의존이 꺼지면 함께 꺼진다(언리얼 Developer 모듈)
    };

    /** @brief 모듈이 도는 플랫폼 비트입니다(매니페스트 `_listExcludedPlatform` 의 낱말이 열거자 이름이다). */
    ENUM()
    enum class ModulePlatform : uint8
    {
        Windows = 1 << 0,
        Linux   = 1 << 1,
        Android = 1 << 2,
        Web     = 1 << 3,
    };

    /** @brief 모듈이 들어가는 빌드 구성 비트입니다(Dev = 배포본이 아닌 모든 구성. 매니페스트 `_listConfiguration` 의 낱말이 열거자 이름이다). */
    ENUM()
    enum class ModuleConfiguration : uint8
    {
        Dev      = 1 << 0,
        Shipping = 1 << 1,
    };

    /** @brief 모듈이 들어가는 빌드 타깃 비트입니다(`_listTarget`). 빌드 타깃 Game 은 둘 다를 담습니다. */
    ENUM()
    enum class ModuleTarget : uint8
    {
        Client = 1 << 0, ///< 플레이어 실행 파일(App)
        Server = 1 << 1, ///< 전용 서버 실행 파일(Server)
    };
} // namespace sw

namespace sw
{
    /** @brief `major.minor.patch` 버전입니다. 모듈 매니페스트와 모드 매니페스트(`ModManifest`)가 함께 씁니다. */
    struct SW_API ModuleVersion
    {
        static constexpr uint64 kMaxPart = 1000000; ///< 칸 하나의 상한(포함)

        uint32 _major{ 0 };
        uint32 _minor{ 0 };
        uint32 _patch{ 0 };

        /** @brief `"1.2.3"` 를 읽습니다(세 숫자가 모두 있고 칸마다 0 ~ `kMaxPart`). 형식이 틀리면 false 입니다(로그는 부르는 쪽이 남긴다). */
        [[nodiscard]] static bool parse( string_view text, ModuleVersion& outVersion );
        /** @brief @p minimum 보다 같거나 높으면 true 입니다. */
        bool isAtLeast( const ModuleVersion& minimum ) const;
        /** @brief `"1.2.3"` 형식의 문자열로 만듭니다. */
        string toString() const;

        bool operator==( const ModuleVersion& other ) const { return _major == other._major && _minor == other._minor && _patch == other._patch; }
        bool operator!=( const ModuleVersion& other ) const { return ( *this == other ) == false; }
    };
} // namespace sw

namespace sw
{
    /** @brief 의존 하나입니다. 이름과 (있으면) 최소 버전을 가집니다. */
    struct ModuleDependency
    {
        string        _name;
        ModuleVersion _minVersion;
    };
} // namespace sw

namespace sw
{
    /** @brief 프로젝트가 모듈 하나를 켜거나 끕니다(`.uproject` 의 Plugins 항목에 해당). 매니페스트 `_listModuleOverride` 의 원소와 같은 모양이다. */
    REFLECT()
    struct SW_API ModuleOverride
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Name of the module to turn on or off" )
        string _name;
        PROPERTY( Tooltip = "true turns the module on, false turns it off" )
        bool _bEnabled{ SW_TRUE };
    };
} // namespace sw

namespace sw
{
    /** @brief 매니페스트 파일의 의존 항목입니다. 버전은 글(`"1.2.3"`)로 적고 `ModuleVersion::parse` 가 읽는다. */
    REFLECT()
    struct SW_API ModuleDependencyFile
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Name of the module that has to load first" )
        string _name;
        PROPERTY( Tooltip = "Lowest accepted version as major.minor.patch (empty accepts any)" )
        string _minVersion;
    };
} // namespace sw

namespace sw
{
    /** @brief `_kind` 를 적지 않았음을 알아보는 값입니다(열거자 어느 것도 아니다). */
    inline constexpr ModuleKind kModuleKindUnset = static_cast<ModuleKind>( 0xFF );

    /**
     * @brief `<모듈>.module.json` 이 담는 내용입니다. `ModuleCatalog::parseManifest` 가 리플렉션으로 읽어(모르는 키 · 읽지 못한 값은 오류) `ModuleManifest` 로 옮깁니다.
     * @details 읽은 값의 의미 검사(필수 · 버전 형식 · 파일 이름 · 에디터 확장 규칙)는 `parseManifest` 가 한다. 키 이름은 빌드 쪽 모델(`Scripts/common/module_manifest.py`)과 같다.
     */
    REFLECT()
    struct SW_API ModuleManifestFile
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Module name (= CMake target = file name before .module.json)" )
        string _name;
        PROPERTY( Tooltip = "Version as major.minor.patch" )
        string _version;
        PROPERTY( Tooltip = "Module kind: GameFramework, Kit, Game, Editor, RHI or EditorExtension (required)" )
        ModuleKind _kind{ kModuleKindUnset };
        PROPERTY( Tooltip = "Human readable description" )
        string _description;
        PROPERTY( Tooltip = "Modules that load first" )
        vector<ModuleDependencyFile> _listDependency;
        PROPERTY( Tooltip = "Platforms the module is not built for: Windows, Linux, Android, Web (the default is every platform)" )
        vector<ModulePlatform> _listExcludedPlatform;
        PROPERTY( Tooltip = "Build configurations the module is built for: Dev, Shipping (at least one)" )
        vector<ModuleConfiguration> _listConfiguration;
        PROPERTY( Tooltip = "Executables that load the module: Client, Server (at least one)" )
        vector<ModuleTarget> _listTarget;
        PROPERTY( Tooltip = "Whether the module is on unless the project turns it off" )
        bool _bEnabledByDefault{ true }; ///< NOLINT(sw-bool-flag): 집합체다(중괄호 · 지정 초기화로 만든다) — C++17 비트필드는 기본값을 둘 수 없어 `T x;` 가 값을 남기지 않는다
        PROPERTY( Tooltip = "Only the Game module (the project) lists these: modules it turns on or off" )
        vector<ModuleOverride> _listModuleOverride;
    };
} // namespace sw

namespace sw
{
    /** @brief 매니페스트 하나입니다. */
    struct ModuleManifest
    {
        string                   _name;               ///< 모듈 이름(= CMake 타깃 = 파일 이름 앞부분)
        string                   _description;        ///< 사람이 읽는 설명
        string                   _sourcePath;         ///< 읽은 파일(오류 메시지용)
        vector<ModuleDependency> _listDependency;     ///< 먼저 올라와야 하는 모듈
        vector<ModuleOverride>   _listModuleOverride; ///< 프로젝트(게임 모듈)만 쓴다. 다른 모듈의 켜짐을 바꾼다
        ModuleVersion            _version;
        ModuleKind               _kind{ ModuleKind::Kit };
        uint8                    _platformMask{ 0 };      ///< `ModulePlatform` 비트
        uint8                    _configurationMask{ 0 }; ///< `ModuleConfiguration` 비트
        uint8                    _targetMask{ 0 };        ///< `ModuleTarget` 비트
        bool                     _bEnabledByDefault{ true };

        /** @brief 의존 모듈의 이름만 적힌 순서대로 모은 목록입니다(리로드 관리자에 넘기는 의존 — 버전 조건은 해석이 이미 봤다). */
        [[nodiscard]] vector<string> collectDependencyNames() const
        {
            vector<string> listName;
            listName.reserve( _listDependency.size() );
            for ( const ModuleDependency& dependency : _listDependency )
            {
                listName.push_back( dependency._name );
            }
            return listName;
        }
    };
} // namespace sw

namespace sw
{
    /** @brief 해석할 조건입니다. */
    struct ModuleResolveContext
    {
        ModulePlatform      _platform{ ModulePlatform::Windows };
        ModuleConfiguration _configuration{ ModuleConfiguration::Dev };
        string              _projectModule{ "SWGame" }; ///< 켜기/끄기 테이블을 가진 모듈(활성 게임)
        /** @brief 이 호스트가 로드하는 대상(`ModuleTarget` 비트)입니다. App 은 `getBuildTargetMask()`, Server 실행 파일은 `ModuleTarget::Server` 입니다. */
        uint8 _targetMask{ static_cast<uint8>( ModuleTarget::Client ) | static_cast<uint8>( ModuleTarget::Server ) };
    };

    /**
     * @brief 도구 프로그램이 매니페스트 없이 제 것으로 올리는 모듈입니다(부하 봇의 `OnlineLoadBotCore`). `ModuleCatalog::addProgramModule` 이 해석 결과에 더합니다.
     * @details 언리얼 Program 타깃이 쓸 플러그인을 제 타깃 규칙에 적는 자리다. 매니페스트로 두면 빌드 쪽 해석(`resolve_modules.py`)이 키트로 보고 App · Server 에도 싣는다.
     */
    struct ProgramModule
    {
        const utf8*             _pName;          ///< 모듈 이름(라이브러리 파일 이름 앞부분)
        span<const utf8* const> _listDependency; ///< 먼저 올라와야 하는 모듈(GameFramework · 키트). 하나라도 꺼져 있으면 해석이 실패한다
    };
} // namespace sw

namespace sw
{
    /** @brief 꺼진 모듈 하나와 그 이유입니다. */
    struct ModuleInactiveEntry
    {
        string _name;
        string _reason; ///< "disabled by the project" · "not available on Linux" · "not built for Shipping" · "not built for the Server target" · "disabled by default"
    };
} // namespace sw

namespace sw
{
    class ModuleCatalog;

    /** @brief 해석 결과입니다. */
    struct SW_API ModuleResolution
    {
        vector<string>              _listLoadOrder; ///< 켜진 모듈의 로드 순서(의존이 먼저, 동점은 이름 순)
        vector<ModuleInactiveEntry> _listInactive;  ///< 꺼진 모듈(이름 순)

        /** @brief @p name 이 켜져 있으면 true 입니다. */
        bool isActive( string_view name ) const;
        /** @brief 로드 순서를 @p moduleName 과 그것이 (건너서) 의존하는 것만 남깁니다. 켜진 모듈이 아니면(엔진 · 개발 도구 이미지) 빈 순서가 됩니다. */
        void keepOnly( const ModuleCatalog& catalog, string_view moduleName );
        /** @brief 켜진 모듈 가운데 종류가 @p kind 인 것의 매니페스트를 로드 순서대로 @p outListManifest 에 채웁니다(에디터 확장 올리기). */
        void collectLoadOrderOfKind( const ModuleCatalog& catalog, ModuleKind kind, vector<const ModuleManifest*>& outListManifest ) const;
    };
} // namespace sw

namespace sw
{
    /**
     * @class ModuleCatalog
     * @brief 매니페스트 묶음입니다. 읽고(`loadFolder`, `addManifest`) 해석합니다(`resolve`).
     */
    class SW_API ModuleCatalog
    {
    public:
        /** @brief 매니페스트 파일 이름 끝입니다(`Game_Voxel.module.json`). */
        static constexpr const utf8* kManifestExtension = ".module.json";
        /** @brief 빌드가 매니페스트를 복사해 두는 실행 파일 옆 폴더 이름입니다. */
        static constexpr const utf8* kCatalogFolder = "Modules";

        /**
         * @brief JSON 매니페스트 하나를 `ModuleManifestFile` 로 읽어 옮깁니다. 모르는 키, 종류, 플랫폼, 구성, 틀린 버전, 빈 이름은 오류입니다.
         * @param sourcePath 오류 메시지에 적을 경로. 파일 이름이 있으면 `<_name>.module.json` 과 같아야 합니다.
         */
        [[nodiscard]] static expected<void> parseManifest( string_view jsonText, string_view sourcePath, ModuleManifest& outManifest );

        /** @brief 매니페스트를 더합니다. 같은 이름이 이미 있으면 오류입니다. */
        [[nodiscard]] expected<void> addManifest( ModuleManifest manifest );
        /** @brief 폴더의 `*.module.json` 을 모두 읽어 더합니다. 폴더가 없거나 하나라도 틀리면 그 까닭입니다. */
        [[nodiscard]] expected<void> loadFolder( const AbsolutePath& folderPath );

        /** @brief 이름으로 찾습니다. 없으면 nullptr 입니다. */
        const ModuleManifest* findManifest( string_view name ) const;
        /** @brief 담긴 매니페스트 수입니다. */
        size_t getManifestCount() const { return _listManifest.size(); }
        /** @brief 담긴 매니페스트 전부입니다(읽은 순서). */
        const vector<ModuleManifest>& getManifests() const { return _listManifest; }
        /**
         * @brief 프로젝트 모듈 @p projectModule 의 켜기/끄기 테이블에서 @p moduleName 을 @p bEnabled 로 정합니다(사본에서 미리 해석해 볼 때 씁니다. 모듈 창이 그렇습니다).
         * @return 프로젝트 매니페스트가 없으면 false 입니다.
         */
        [[nodiscard]] bool setProjectOverride( string_view projectModule, string_view moduleName, bool bEnabled );

        /**
         * @brief 켜진 모듈과 로드 순서를 정합니다.
         * @details 켜짐 조건은 (프로젝트 테이블에 있으면 그 값, 없으면 `_bEnabledByDefault`)이고 이 플랫폼과 구성에 있어야 한다. 프로젝트 모듈은 항상 켜져 있다.
         *          켜진 모듈의 의존은 모두 있어야 하고(없으면 오류), 켜져 있어야 하고(꺼졌으면 오류이며 무엇이 껐는지 알려 준다), 최소 버전 이상이어야
         *          하며, 순환이 없어야 한다(있으면 그 경로를 알려 준다). 프로젝트 테이블의 모르는 이름도 오류다.
         */
        [[nodiscard]] expected<void> resolve( const ModuleResolveContext& context, ModuleResolution& outResolution ) const;
        /**
         * @brief `resolve` 결과 @p inoutResolution 에 도구 프로그램의 모듈 @p program 을 Kit 매니페스트로 더하고, 로드 순서를 그 모듈과 의존만 남깁니다(`ModuleResolution::keepOnly`).
         * @details 게임 모듈과 프로그램이 쓰지 않는 키트는 빠진다. 프로젝트가 끈 의존을 빼고 넘기지 않고 오류로 멈춘다.
         * @return 의존이 꺼졌거나 없거나 같은 이름의 모듈이 이미 있으면 그 까닭입니다.
         */
        [[nodiscard]] expected<void> addProgramModule( const ProgramModule& program, ModuleResolution& inoutResolution );

        /** @brief 지금 빌드의 플랫폼입니다. */
        static ModulePlatform getCurrentPlatform();
        /** @brief 지금 빌드의 구성입니다(배포본이면 Shipping). */
        static ModuleConfiguration getCurrentConfiguration();
        /** @brief 이 빌드가 담는 대상입니다(`build::kWithClientCode` 는 Client, `build::kWithServerCode` 는 Server). CMake 해석이 쓴 마스크와 같습니다. */
        static uint8 getBuildTargetMask();

    private:
        vector<ModuleManifest> _listManifest;
    };
} // namespace sw
