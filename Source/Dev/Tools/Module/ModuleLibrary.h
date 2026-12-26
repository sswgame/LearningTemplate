/**
 * @file ModuleLibrary.h
 * @brief 동적 모듈 라이브러리 하나를 올리고 내리는 형식입니다. 라이브러리 소유, 엔진 ABI 대조, 정적 등록자 떼기, 모듈 타입 등록 · 해제가 한 수명에 묶인다.
 * @details 언리얼 `FModuleManager::LoadModule` · `UnloadModule` 자리다. 핫 리로드(`ModuleHotReloadManager` 의 공용 모듈 · 리로드 모듈 · 섀도 복사본), 헤드리스 에디터 작업
 *          (`EditorModuleHeadlessSession`), 퍼즈 하네스(`FuzzEngineScope`)가 이 입구를 지나 ABI 대조 순서, 실패한 라이브러리 처리, 내리기 순서가 한 가지다.
 *          내리기는 `unload` 하나이고 소멸이 부르므로 등록을 걷지 않고 라이브러리를 내리는 꼴은 짓지 못한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/CoreFwd.h"
#include "Core/Module/DynamicLibrary.h"

#include "Engine/System/Module/ModuleAutoRegisterHeads.h"

namespace sw
{
    /**
     * @class ModuleLibrary
     * @brief 올린 모듈 라이브러리 하나입니다. 이동 전용이고 소멸 · `unload` 가 타입 등록을 걷은 뒤 라이브러리를 내린다. 빈 값은 아무것도 하지 않는다.
     */
    class SW_DEV_TOOLS_API ModuleLibrary final
    {
    public:
        ModuleLibrary() noexcept;
        /** @brief 이미 올린 이미지 @p library 와 그것이 단 등록자 머리 @p heads 를 넘겨받습니다(`open` 의 끝 걸음). 타입은 아직 올리지 않은 상태다. */
        ModuleLibrary( string_view moduleName, DynamicLibrary library, const engine::ModuleAutoRegisterHeads& heads );
        ~ModuleLibrary();

        ModuleLibrary( const ModuleLibrary& )            = delete;
        ModuleLibrary& operator=( const ModuleLibrary& ) = delete;
        ModuleLibrary( ModuleLibrary&& other ) noexcept;
        /** @brief 쥔 모듈을 먼저 내리고(`unload`) @p other 를 넘겨받습니다. */
        ModuleLibrary& operator=( ModuleLibrary&& other ) noexcept;

        /**
         * @brief 모듈 폴더(`Bin/Modules` · `Bin`)에서 @p moduleName 을 찾아 올리고(`open`) 타입을 등록합니다(`registerTypes`).
         * @return 파일이 없거나 올리지 못하면 빈 값입니다. 파일이 없을 때는 로그를 남기지 않는다(없어도 되는 모듈이 있어 부르는 쪽이 정한다).
         */
        [[nodiscard]] static ModuleLibrary load( string_view moduleName );
        /**
         * @brief @p libraryPath(섀도 복사본일 수 있다)를 올리고, 엔진 ABI 다이제스트를 대조하고, 라이브러리가 단 정적 등록자를 떼어 둡니다. 타입은 아직 올리지 않는다.
         * @details 핫 리로드가 옛 라이브러리를 둔 채 새 이미지를 거절할 수 있는 자리다 — 커밋할 때 `registerTypes` 를 부른다.
         *          들어올 때 전역 등록자 머리는 비어 있어야 한다(올릴 때마다 걷는다). 등록자 이름이 @p moduleName 과 다르면 거절한다(`engine::ModuleRegistrationUtil::verifyModuleAutoRegisterNames`).
         * @return 올리지 못했거나 대조 · 등록자 검사에 걸리면 이유를 남기고(로드 실패는 OS 오류 경고) 빈 값입니다. 걸린 라이브러리는 내린다.
         */
        [[nodiscard]] static ModuleLibrary open( string_view moduleName, const AbsolutePath& libraryPath );

        /**
         * @brief `open` 이 떼어 둔 등록자로 모듈 타입 · 전역 변수 · 모듈 서브시스템 · 등록 줄을 올립니다. 이미 올렸으면 아무것도 하지 않고 true 다.
         * @details `unregisterTypes` 뒤에 다시 부르면 같은 등록자로 전부 다시 올린다. 게임 호스트 루프가 인스턴스를 부수며 걷은 뒤 같은 이미지로 다시 세우는 길이다.
         * @return 빈 값이거나 등록이 지면(`engine::ModuleRegistrationUtil::registerModuleTypes` 가 올린 것을 걷었다) false 입니다. 부르는 쪽은 그 모듈을 쓰지 않는다.
         */
        [[nodiscard]] bool registerTypes();
        /** @brief 올린 타입을 모듈 이름으로 걷습니다(`engine::ModuleRegistrationUtil::unregisterModuleTypes`). 라이브러리는 그대로 둔다(리로드가 새 이미지를 올리기 전). */
        void unregisterTypes();
        /**
         * @brief 타입 등록을 걷고 라이브러리를 내립니다. 빈 값이 된다.
         * @details 엔진 서비스가 이미 내려갔으면 등록을 걷을 곳이 없다. 그때 라이브러리를 내리면 정적 등록이 내려간 코드를 가리키므로 프로세스 끝까지 둔다.
         *          `keepLoadedForProcessLifetime` 를 부른 모듈도 등록만 걷고 라이브러리는 둔다.
         */
        void unload();
        /** @brief 내릴 때 등록만 걷고 라이브러리는 프로세스 끝까지 둡니다. 정적 소멸자가 그 코드를 부르는 모듈(퍼즈 하네스가 올린 키트)이 쓴다. */
        void keepLoadedForProcessLifetime() { _bKeepLoaded = SW_TRUE; }
        /**
         * @brief 타입을 걷은 라이브러리를 넘겨주고 빈 값이 됩니다. 핫 리로드가 옛 이미지의 언로드를 미룰 때(`DeferredLibraryUnloadQueue`) 쓴다.
         * @note 타입이 올라 있으면 단언한다 — 등록을 걷지 않은 라이브러리가 밖으로 나가면 그 라이브러리를 내리는 쪽이 등록을 모른다.
         */
        [[nodiscard]] DynamicLibrary releaseLibrary();

        /** @brief 라이브러리를 쥐고 있으면 true 입니다. */
        [[nodiscard]] bool isValid() const noexcept { return _library.isValid(); }
        /** @brief 타입을 올려 두었으면 true 입니다. */
        [[nodiscard]] bool isEveryTypeRegistered() const noexcept { return _bTypesRegistered == SW_TRUE; }
        /** @brief 모듈 이름입니다(빈 값이면 빈 글). */
        [[nodiscard]] const string& getName() const noexcept { return _name; }
        /** @brief 빌려 줄 비소유 뷰입니다. 이 객체가 내리면 뷰도 낡는다. */
        [[nodiscard]] DynamicLibraryView getView() const noexcept { return _library.getView(); }

    private:
        string                          _name;
        DynamicLibrary                  _library;
        engine::ModuleAutoRegisterHeads _heads; ///< `open` 이 떼어 둔 이 이미지의 등록자 머리. `registerTypes` 가 올리고, 걷은 뒤 다시 올릴 때도 쓴다(내릴 때 비운다)
        uint8                           _bTypesRegistered : 1;
        uint8                           _bKeepLoaded      : 1;
        [[maybe_unused]] uint8          _reserved         : 6;
    };
} // namespace sw
