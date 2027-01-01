/**
 * @file ModuleHotReloadController.h
 * @brief 호스트(App · Server)가 소유하는 모듈 핫 리로드입니다 — `ModuleHotReloadManager` 의 수명, 리로드 요청, 프레임마다의 교체, 그리고 자동화 창구(`module.reload` · 감시 값 `Module.*`)입니다.
 * @details App 과 Server 가 같은 모양으로 씁니다. 리로드를 거는 입력(단축키)은 그 입력을 아는 호스트가 정하고 여기에는 `requestReload` 로 넘깁니다.
 *          개발 도구(DevTools.dll)에만 있다 — 배포는 모듈이 정적 링크라 리로드할 것이 없고 DevTools 를 짓지 않는다. 호스트는 개발 계층(`IDevToolsModule`)으로 닿는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

#include "Dev/Tools/Module/HotReload/IModuleImageSource.h"

#include "Engine/Base/Module/IDevToolsModule.h"

namespace sw
{
    struct ModuleResolution;
    struct ProgramModule;

    class DebugKeyActionsSubsystem;
    class FileChangeWatcher;
    class ModuleHotReloadManager;
    class ModuleCatalog;
    class ModuleLoaderSubsystem;
    class SubsystemCollection;

    /** @class BuiltModuleImageSource @brief `DynamicLibrary` 의 모듈 폴더, `ModuleShadowCopy`, `ModuleLibrary::open` 으로 잇습니다. */
    class BuiltModuleImageSource final : public IModuleImageSource
    {
    public:
        [[nodiscard]] AbsolutePath  getModuleFolder() const override;
        [[nodiscard]] AbsolutePath  findModulePath( string_view moduleName ) const override;
        [[nodiscard]] bool          writeShadowCopy( const ShadowCopyParams& params, ShadowCopySerials& inoutSerials, ShadowLibraryNameState& inoutLibraryName, AbsolutePath& outShadowPath ) override;
        [[nodiscard]] ModuleLibrary openLibrary( string_view moduleName, const AbsolutePath& libraryPath ) override;
    };

    /**
     * @class ModuleHotReloadController
     * @brief 호스트가 값 멤버로 들고 직접 부릅니다. Shipping 에는 리로드할 모듈이 없어 매니저가 없고 모든 함수가 아무것도 하지 않습니다.
     * @details `initialize` 가 자신을 호스트 범위에 겁니다(`SubsystemCollection::registerBorrowed`). 개발 명령 `module.reload` 와 감시 값 `Module.*` 는 `engine::EngineScopeUtil::findSubsystem<ModuleHotReloadController>()`
     *          로 엔진 범위에서 호스트 범위까지 올라가 찾습니다 — 정적 포인터 창구를 두지 않습니다. 모듈 DLL 을 언로드할 수 있는 곳은 "씬은 사라졌고 서비스는 아직 있는" 좁은 구간뿐이라
     *          매니저 종료와 범위에서 풀기는 호스트 범위의 모듈 라이브러리 창구(`ModuleLoaderSubsystem`)의 씬 뒤 훅에 겁니다.
     *          등록 매크로(개발 명령 · 감시 값)는 이 클래스의 `.cpp` 에 있습니다. 호스트가 이 클래스를 부르므로 정적 라이브러리에서도 그 오브젝트가 링크에서 빠지지 않습니다.
     */
    class ModuleHotReloadController
    {
    public:
        ModuleHotReloadController();
        ~ModuleHotReloadController();

        ModuleHotReloadController( const ModuleHotReloadController& )            = delete;
        ModuleHotReloadController& operator=( const ModuleHotReloadController& ) = delete;

        /**
         * @brief 모듈 매니페스트를 읽어 @p targetMask(`ModuleTarget` 비트)로 해석해 @p moduleLibraryHost 에 넘기고, 매니저를 만들어 자신을 @p hostScope 에 걸며,
         *        @p moduleLibraryHost 의 씬 뒤 훅에 매니저 종료를 겁니다.
         * @details 모듈을 로드하는 GameHostLoop 보다 먼저 불러야 합니다. GameHostLoop 가 이 매니저로 모듈을 로드하고 리로드 콜백을 등록합니다.
         *          App 은 `ModuleCatalog::getBuildTargetMask()`, 전용 서버는 `ModuleTarget::Server` 를 넘깁니다. 배포는 모듈을 정적으로 링크해 매니페스트가 없다 —
         *          아무것도 하지 않고 true 다(@p outCatalog · @p outResolution 은 비어 있다).
         *          도구 프로그램(@p pProgram)은 그 모듈과 의존만 남기고 원본을 연다(`ModuleOpenMode::Direct`). 프로그램 모듈은 의존을 이름으로 링크하므로 복사본을 열면 원본이 한 번 더 올라온다.
         * @return 매니페스트를 읽거나 해석하지 못하면 false 입니다(기동 실패).
         */
        [[nodiscard]] bool initialize( uint8 targetMask, const ProgramModule* pProgram, SubsystemCollection& hostScope, ModuleLoaderSubsystem& moduleLibraryHost, FileChangeWatcher& fileWatch,
                                       ModuleCatalog& outCatalog, ModuleResolution& outResolution );

        /**
         * @brief 리로드 단축키가 이번 프레임에 눌렸으면 리로드를 요청합니다(Ctrl+F7 게임, 에디터 모드의 Ctrl+F6 에디터).
         * @details 디버그 키 갱신은 개발 계층(`DevToolsModule::pollShellActions`)이 한다 — 정적 모듈 구성에도 콘솔 키가 살아야 해서 이 컨트롤러 밖으로 뺐다.
         */
        void pollReloadActions( const DebugKeyActionsSubsystem& debugKeys, HostType hostType );
        /** @brief 요청된 모듈 교체를 실행합니다. 틱 직전(게임 업데이트 뒤, 씬 틱 앞)에 부릅니다. 여기서 DLL 이 바뀌고 인스턴스가 새로 만들어집니다. */
        void update();

        /** @brief 핫 리로드 매니저입니다. Shipping 에서는 항상 nullptr 이고, 받는 쪽이 그 경우를 처리합니다. */
        ModuleHotReloadManager* findModuleHotReloadManager() const;

        // --- 자동화 창구(개발 명령 `module.reload` · 감시 값 `Module.*`) ---------------------------------------------------------------------------------
        /**
         * @brief `module.reload` — 실린 모듈이면 리로드를 예약하고 끝을 볼 완료 수를 적습니다(`isReloadPending`).
         * @return 그 이름의 모듈이 실려 있지 않으면 false 입니다.
         */
        [[nodiscard]] bool queueReload( const utf8* pModuleName );
        /**
         * @brief 시나리오 단계 `<RebuildModule>` — 실린 모듈 타깃을 다시 짓고(빌드 도구를 부르는 `ModuleCompiler`), 성공하면 매니저가 그 모듈을 갈아 끼웁니다.
         * @details 컴파일러는 이 컨트롤러가 처음 부를 때 만든다(빌드 시작 · 끝을 매니저의 빌드 감시에 알린다). 끝은 `isReloadPending` 으로 본다:
         *          빌드 중이면 true, 빌드가 실패하면 false(옛 이미지로 계속 돈다 — 실패는 매니저가 리로드 집계에 적는다), 성공하면 교체가 끝날 때까지 true 다.
         * @return 그 이름의 모듈이 실려 있지 않거나 이미 빌드 중이면 false 입니다.
         */
        [[nodiscard]] bool queueRebuild( const utf8* pModuleName );
        /** @brief `queueReload` · `queueRebuild` 로 예약한 일이 아직 끝나지 않았으면 true 입니다(그래프가 깨졌거나 다시 짓기가 실패했으면 끝난 것으로 봅니다). 앞선 리로드 횟수와 무관합니다. */
        bool isReloadPending() const;

    private:
        /** @brief @p pModuleName 모듈과 그것에 의존하는 모듈의 리로드를 요청합니다(단축키 · 개발 명령). 실제 교체는 `update` 가 합니다. */
        void requestReload( const utf8* pModuleName );

    private:
        /** @brief 구성의 리로드 상태입니다(구현 파일에만 있다 — Dev 는 매니저 · 범위 · 훅, Shipping 은 비어 있다). */
        struct State;
        unique_ptr<State> _pState;
    };
} // namespace sw
