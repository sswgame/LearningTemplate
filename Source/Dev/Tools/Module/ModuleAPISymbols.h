/**
 * @file ModuleAPISymbols.h
 * @brief 동적 모듈 라이브러리에서 API 표를 받는 절차입니다. 게임 적재기(`DynamicGameModuleLoader`) · 에디터 호스트(`EditorHostModule`) · 헤드리스 작업(`EditorModuleHeadlessSession`)이 같이 씁니다.
 * @details 배포 구성은 모듈을 정적으로 링크해 라이브러리에서 표를 찾지 않는다. 받은 표로 인스턴스를 만들고 내리는 절차는 호스트도 쓰므로 엔진(`ModuleInstanceUtil`)에 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Log/Logger.h"
#include "Core/Module/DynamicLibrary.h"

#include "Engine/Base/Module/EngineABIUtil.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    /**
     * @struct ModuleAPISymbols
     * @brief 모듈 라이브러리에서 API 표를 받는 데 쓰는 심볼 이름과 그 절차입니다. 에디터 · 게임이 같은 절차를 이 이름만 바꿔 씁니다.
     */
    struct ModuleAPISymbols
    {
        const utf8* _pModuleName; ///< 모듈 이름 — 빌드가 박은 엔진 ABI 다이제스트 심볼(`sw_moduleEngineABIDigest_<이름>`)을 고른다
        const utf8* _pExportSymbol;
        const utf8* _pModuleLabel;

        /**
         * @brief 모듈 라이브러리의 ABI 를 대조하고 API 표를 받습니다(에디터 · 게임 공통). 받지 못하면 @p outAPI 는 빈 표입니다.
         * @details 리로드 전 검사(`is*LibraryUsable`)와 바인딩(`link*API`)이 같은 절차를 씁니다.
         *          ABI 는 모든 동적 모듈과 같은 엔진 다이제스트로 대조한다(`engine::EngineABIUtil::isModuleBuiltWithThisEngine`). `create` · `destroy` 가 있는지만 보면 막지 못한다 —
         *          그 둘은 표 맨 앞이라 가운데에 칸을 끼워도 채워진다. 핫 리로드는 모듈만 다시 빌드해 이 어긋남이 생기는 바로 그 상황이다.
         */
        template <typename TAPI, typename TExportFn>
        [[nodiscard]] bool exportAPI( DynamicLibraryView library, TAPI& outAPI ) const
        {
            outAPI = {};
            if ( library.isValid() == false || engine::EngineABIUtil::isModuleBuiltWithThisEngine( library, _pModuleName ) == false )
                return false;
            const TExportFn pfnExport = reinterpret_cast<TExportFn>( library.findSymbol( _pExportSymbol ) );
            if ( pfnExport == nullptr || pfnExport( &outAPI ) == false )
            {
                outAPI = {};
                SW_LOG_ERROR_ID( "ModuleAPISymbols.ModuleDoesNotExport", "The %# module does not export its API table (%#)", _pModuleLabel, _pExportSymbol );
                return false;
            }
            return true;
        }

        /** @brief 새 라이브러리로 리로드해도 되는지(ABI 가 맞고 API 표에 만들기 · 부수기가 있는지) 봅니다 — 리로드 전 검사(에디터 · 게임 공통). */
        template <typename TAPI, typename TExportFn>
        [[nodiscard]] bool isLibraryUsable( DynamicLibraryView library ) const
        {
            TAPI api{};
            return exportAPI<TAPI, TExportFn>( library, api ) && api.create != nullptr && api.destroy != nullptr;
        }
    };

    /** @brief 에디터 모듈 라이브러리의 ABI · API 표 심볼 이름입니다. 인스턴스 경로(`EditorHostModule`)와 헤드리스 작업(`EditorModuleHeadlessSession`)이 같이 씁니다. */
    inline constexpr ModuleAPISymbols kEditorModuleSymbols{ config::kTargetEditorModule, "exportEditorAPI", "Editor" };
} // namespace sw
