/**
 * @file EditorModuleDetail.h
 * @brief 모듈 창 상세 영역 한 모듈의 내용(값)과, 모듈 켜고 끄기의 ImGui 없는 반쪽(프로젝트 매니페스트의 `_listModuleOverride` 고쳐 쓰기 · 바꿨을 때의 미리보기)입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

namespace sw
{
    struct ModuleInactiveEntry;
    struct ModuleResolution;

    class ModuleCatalog;
} // namespace sw

namespace sw::editor
{
    /**
     * @struct EditorModuleDetail
     * @brief 모듈 창 상세 영역 한 모듈의 내용입니다. 정적 함수는 언리얼 Plugins 창의 켜고 끄기에 해당합니다.
     * @details 빌드가 모듈을 정하기 때문에 실행 중에 켜지 않고, 매니페스트를 고친 뒤 빌드하고 다시 시작합니다.
     */
    struct SW_EDITOR_API EditorModuleDetail
    {
        string         _name;
        string         _description;
        string         _version;
        vector<string> _listDependency; ///< 이 모듈이 의존하는 모듈(매니페스트 순서)
        vector<string> _listDependent;  ///< 이 모듈에 직접 의존하는 모듈(이름 순)
        bool           _bEnabledByDefault{ true };
        bool           _bHasOverride{ false };     ///< 프로젝트 매니페스트에 이 모듈 줄이 있다
        bool           _bOverrideEnabled{ false }; ///< `_bHasOverride` 일 때 그 줄의 값

        /**
         * @brief 프로젝트 매니페스트 글 @p manifestJSON 의 `_listModuleOverride` 에서 @p moduleName 을 @p bEnabled 로 둔 새 글을 씁니다.
         * @details 그 모듈의 기본(@p bEnabledByDefault)과 같아지면 줄을 지웁니다 — 덮어쓰기는 기본과 다를 때만 남깁니다. 들여쓰기는 4 칸입니다. 형식이 틀리면 false 입니다.
         */
        [[nodiscard]] static bool setOverride( string_view manifestJSON, string_view moduleName, bool bEnabled, bool bEnabledByDefault, string& outManifestJSON );
        /**
         * @brief 해석 @p before 에서 @p after 로 갈 때 켜짐이 바뀌는 모듈(고른 모듈과 의존 때문에 함께 바뀌는 것)을 모읍니다.
         */
        static void diffResolution( const ModuleResolution& before, const ModuleResolution& after, vector<ModuleInactiveEntry>& outListNewlyInactive, vector<string>& outListNewlyActive );
        /**
         * @brief 모듈 창 상세 영역(언리얼 Plugins 상세 · 유니티 Package Manager 상세)에 보일 @p moduleName 의 정보를 @p catalog 에서 모읍니다.
         * @details 역의존(이 모듈에 직접 의존하는 모듈)은 이름 순입니다. 현재 덮어쓰기는 모듈 표가 적어 둔 프로젝트 매니페스트의 값입니다.
         * @return 그 모듈이 카탈로그에 없으면 false 입니다.
         */
        [[nodiscard]] static bool tryMakeDetail( const ModuleCatalog& catalog, string_view moduleName, EditorModuleDetail& outDetail );
    };
} // namespace sw::editor
