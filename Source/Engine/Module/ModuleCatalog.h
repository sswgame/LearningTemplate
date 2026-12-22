/**
 * @file ModuleCatalog.h
 * @brief 빌드가 쓴 모듈 표(`Bin/ModuleTable.txt`)입니다. 켜짐 · 꺼진 까닭 · 적재 순서는 빌드가 정했고 런타임은 읽기만 합니다.
 * @details 매니페스트(`Source/` 아래 `<모듈>.module.json`)를 읽고 해석하는 코드는 `Scripts/generators/resolve_modules.py` 하나다(표의 줄 꼴도 그 머리말). 언리얼 UBT 가 실행 파일 옆
 *          `.modules` 를 쓰고 엔진이 읽는 자리다. 매니페스트 칸의 뜻은 다음과 같다.
 *          - 모듈마다 소스 폴더에 매니페스트가 하나 있다. 이름(= CMake 타깃), 버전, 종류, 의존(이름과 최소 버전), 플랫폼, 구성(Dev, Shipping),
 *            대상(Client, Server. `_listTarget` 이며 언리얼 모듈 Type 의 ClientOnly, ServerOnly 에 해당한다), 기본 켜짐을 담는다.
 *          - 키트를 나누는 규칙: 한 기능은 최대 세 모듈이다. 공유 `Game_<X>`(`["Client","Server"]`. 메시지, 직렬화, 프로토콜, 클라이언트 쪽 요청, 게임플레이),
 *            서버 전용 `Game_Server_<X>`(`["Server"]`. 인증, 세션 테이블, 저장소, 관리 명령이며 `Game_<X>` 에 의존한다), 필요할 때만 클라이언트 전용 `Game_Client_<X>`(`["Client"]`. UI)이다.
 *            의존은 서버 전용 → 공유 ← 클라이언트 전용 방향만 허용한다.
 *          - 프로젝트(활성 게임 `SWGame.module.json`)가 `_listModuleOverride` 로 모듈을 켜고 끈다.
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
    /** @brief 모듈 종류입니다(CMake 동적 모듈 레지스트리의 종류와 같은 이름 — 매니페스트 `_kind` 와 모듈 표의 낱말이 열거자 이름이다). */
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
    /** @brief 프로젝트가 모듈 하나를 켜거나 끕니다(`.uproject` 의 Plugins 항목에 해당). 프로젝트 매니페스트 `_listModuleOverride` 의 원소와 같은 모양이다(에디터 모듈 창이 고쳐 쓴다). */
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
    /** @brief 모듈 표의 `module` 줄 하나입니다. */
    struct ModuleManifest
    {
        string         _name;            ///< 모듈 이름(= CMake 타깃)
        string         _description;     ///< 사람이 읽는 설명
        string         _clientOffReason; ///< App 에서 꺼진 까닭. 비면 켜져 있다
        string         _serverOffReason; ///< Server 실행 파일에서 꺼진 까닭. 비면 켜져 있다
        vector<string> _listDependency;  ///< 먼저 올라와야 하는 모듈(매니페스트 순서). 버전 조건은 빌드가 이미 봤다
        ModuleVersion  _version;
        ModuleKind     _kind{ ModuleKind::Kit };
        bool           _bEnabledByDefault{ true };
        bool           _bHasOverride{ false };     ///< 프로젝트 매니페스트에 이 모듈 줄이 있다
        bool           _bOverrideEnabled{ false }; ///< `_bHasOverride` 일 때 그 줄의 값
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 도구 프로그램이 매니페스트 없이 제 것으로 올리는 모듈입니다(부하 봇의 `OnlineLoadBotCore`). `ModuleCatalog::addProgramModule` 이 고른 결과에 더합니다.
     * @details 언리얼 Program 타깃이 쓸 플러그인을 제 타깃 규칙에 적는 자리다. 매니페스트로 두면 빌드의 해석(`resolve_modules.py`)이 키트로 보고 App · Server 에도 싣는다.
     */
    struct ProgramModule
    {
        const utf8*             _pName;          ///< 모듈 이름(라이브러리 파일 이름 앞부분)
        span<const utf8* const> _listDependency; ///< 먼저 올라와야 하는 모듈(GameFramework · 키트). 하나라도 꺼져 있으면 실패한다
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

    /** @brief 호스트 하나가 올릴 모듈입니다. */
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
     * @brief 모듈 표 하나입니다. 읽고(`loadTable`, `parseTable`) 호스트의 몫을 고릅니다(`select`).
     */
    class SW_API ModuleCatalog
    {
    public:
        /** @brief 실행 파일 옆 모듈 표 경로(`Bin/ModuleTable.txt`)입니다. */
        static AbsolutePath findTablePath();

        /** @brief 표 글의 `module` · `resolve` 줄을 읽어 더합니다(`source` · `game` 줄은 `ProcessRoots` 가 읽는다). 모르는 줄 · 칸 수 · 값이 틀리면 오류입니다. */
        [[nodiscard]] expected<void> parseTable( string_view text, string_view sourcePath );
        /** @brief 표 파일을 읽습니다. 없거나 틀리면 그 까닭입니다. */
        [[nodiscard]] expected<void> loadTable( const AbsolutePath& tablePath );
        /** @brief 모듈을 더합니다. 같은 이름이 이미 있으면 오류입니다. */
        [[nodiscard]] expected<void> addManifest( ModuleManifest manifest );

        /** @brief 이름으로 찾습니다. 없으면 nullptr 입니다. */
        const ModuleManifest* findManifest( string_view name ) const;
        /** @brief 담긴 모듈 수입니다. */
        size_t getManifestCount() const { return _listManifest.size(); }
        /** @brief 담긴 모듈 전부입니다(표의 순서 — 켜진 것이 적재 순서대로 먼저). */
        const vector<ModuleManifest>& getManifests() const { return _listManifest; }
        /** @brief 빌드와 같은 구성으로 다시 해석하는 명령(`resolve` 줄 — 실행 파일이 첫 칸)입니다. 모듈 창의 미리 보기가 씁니다. 줄이 없으면 비어 있습니다. */
        const vector<string>& getPreviewCommand() const { return _listPreviewCommand; }

        /**
         * @brief @p targetMask(`ModuleTarget` 비트) 호스트의 적재 순서와 꺼진 모듈(이름 순)을 @p outResolution 에 채웁니다. Client 비트가 없으면 Server 실행 파일입니다.
         */
        void select( uint8 targetMask, ModuleResolution& outResolution ) const;
        /**
         * @brief `select` 결과 @p inoutResolution 에 도구 프로그램의 모듈 @p program 을 Kit 모듈로 더하고, 로드 순서를 그 모듈과 의존만 남깁니다(`ModuleResolution::keepOnly`).
         * @details 게임 모듈과 프로그램이 쓰지 않는 키트는 빠진다. 프로젝트가 끈 의존을 빼고 넘기지 않고 오류로 멈춘다.
         * @return 의존이 꺼졌거나 없거나 같은 이름의 모듈이 이미 있으면 그 까닭입니다.
         */
        [[nodiscard]] expected<void> addProgramModule( const ProgramModule& program, ModuleResolution& inoutResolution );

        /** @brief 이 빌드가 담는 대상입니다(`build::kWithClientCode` 는 Client, `build::kWithServerCode` 는 Server). CMake 해석이 쓴 마스크와 같습니다. */
        static uint8 getBuildTargetMask();

    private:
        vector<ModuleManifest> _listManifest;
        vector<string>         _listPreviewCommand;
    };
} // namespace sw
