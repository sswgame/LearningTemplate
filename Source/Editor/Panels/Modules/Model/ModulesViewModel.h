/**
 * @file ModulesViewModel.h
 * @brief 모듈 창의 모델 — 카탈로그 · 해석, 종류 · 켜짐 필터, 고른 모듈, 켜고 끄기 미리보기(함께 꺼지고 켜지는 모듈), 프로젝트 매니페스트 고쳐 쓰기. ImGui 를 모릅니다.
 * @details 패널(`ModulesPanel`)은 표 · 상세 · 확인 창을 그리고 검색 글 · 팝업 열기만 든다 — 계층 · 인스펙터 `Model/` 과 같은 선이다
 *          (언리얼 Plugins 창이 `IPluginManager` 데이터와 Slate 화면을 나누는 것과 같다). 쓰는 곳은 `Source/Game/Samples/<활성 게임>/SWGame.module.json` 의 `_listModuleOverride` 이고,
 *          적용은 Build(매니페스트가 구성 의존이라 ninja 가 다시 구성한다) 뒤 다시 시작이다.
 *          미리보기는 모듈 표의 `resolve` 명령(빌드가 쓰는 생성기)을 다시 돌려 얻는다 — 해석 규칙은 C++ 에 없다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Common/Job/EditorBackgroundJob.h"

#include "Engine/System/Module/ModuleCatalog.h"

namespace sw::editor
{
    struct EditorModuleDetail;

    /** @brief 켜짐 필터입니다. */
    enum class ModuleStateFilter : uint8
    {
        All,
        On,
        Off,
        Count
    };

    /** @brief 모듈 표 하나를 읽고 이 실행의 대상으로 고른 결과입니다. */
    struct ModuleCatalogSnapshot
    {
        ModuleCatalog    _catalog{};
        ModuleResolution _resolution{}; ///< 읽기에 실패하면 비어 있다(옛 해석을 남기지 않는다)
        string           _loadError{};  ///< 표 읽기가 실패한 까닭. 성공이면 비어 있다
    };

    /** @brief 표 한 줄에 그릴 값입니다. 카탈로그를 받을 때 한 번 만든다(켜짐 · 꺼진 까닭 · 버전 글을 프레임마다 선형 탐색 · 문자열 조립으로 다시 얻지 않는다). */
    struct ModuleRow
    {
        const ModuleManifest* _pManifest{ nullptr }; ///< `_catalog` 의 매니페스트(다음 `applySnapshot` 까지 유효)
        string                _version{};            ///< `ModuleVersion::toString`
        string                _inactiveReason{};     ///< 켜져 있으면 비어 있다
        bool                  _bActive{ false };
    };

    /**
     * @class ModulesViewModel
     * @brief 모듈 창의 상태와 명령입니다. 파일 머리말 참고.
     */
    class ModulesViewModel
    {
    public:
        /** @brief 표에 보이는 종류 순서입니다. */
        static constexpr ModuleKind kArrKindOrder[] = { ModuleKind::GameFramework, ModuleKind::Kit, ModuleKind::EditorExtension, ModuleKind::DevFeature, ModuleKind::RHI, ModuleKind::Editor, ModuleKind::Game };

        ModulesViewModel();

        // ------------------------------------------------------------------------------
        // 1) 카탈로그
        // ------------------------------------------------------------------------------
        /** @brief 모듈 표를 워커에서 다시 읽게 합니다. 결과는 `pollReload` 가 받는다 — 그 앞까지 지난 결과가 남는다. */
        void requestReload();
        /** @brief 끝난 다시 읽기를 받아들입니다. 패널이 그리기마다 부릅니다. 실패했으면 `getLoadError` 가 이유입니다. */
        void pollReload();
        /** @brief 카탈로그를 한 번 읽었으면 true 입니다(모듈이 없어도). */
        bool isReady() const { return _bLoaded == SW_TRUE; }
        /** @brief 모듈 표 @p tablePath 를 이 자리에서 읽고 받아들입니다(테스트는 표를 써서 넘긴다). */
        void                    reloadFrom( const AbsolutePath& tablePath );
        const string&           getLoadError() const { return _loadError; }
        const ModuleCatalog&    getCatalog() const { return _catalog; }
        const ModuleResolution& getResolution() const { return _resolution; }
        /** @brief 해석에서 꺼진 까닭입니다. 켜져 있으면 비어 있습니다. */
        string findInactiveReason( const string& name ) const;
        /** @brief 카탈로그의 모듈마다 한 줄입니다(매니페스트 순서). */
        const vector<ModuleRow>& getRows() const { return _listRow; }

        // ------------------------------------------------------------------------------
        // 2) 필터 · 고름
        // ------------------------------------------------------------------------------
        /** @brief 보일 종류(`ModuleKind` 값, -1 은 전부)입니다. */
        int32             getKindFilter() const { return _kindFilter; }
        void              setKindFilter( int32 kindFilter ) { _kindFilter = kindFilter; }
        ModuleStateFilter getStateFilter() const { return _stateFilter; }
        void              setStateFilter( ModuleStateFilter stateFilter ) { _stateFilter = stateFilter; }
        /** @brief 종류 필터에 맞으면 true 입니다. */
        bool isKindVisible( ModuleKind kind ) const { return _kindFilter < 0 || static_cast<int32>( kind ) == _kindFilter; }
        /** @brief 켜짐 @p bActive 가 켜짐 필터에 맞으면 true 입니다. */
        bool matchesStateFilter( bool bActive ) const;
        /**
         * @brief `kArrKindOrder[kindIndex]` 종류에서 검색 글 @p filterText 와 켜짐 필터에 맞는 줄입니다. 패널이 그리기마다 부릅니다.
         * @details 검색 글 · 켜짐 필터 · 줄(`applySnapshot`)이 바뀐 때에만 종류 모두를 다시 거릅니다.
         */
        const vector<const ModuleRow*>& syncShownRows( uint32 kindIndex, string_view filterText );
        /** @brief 거른 줄을 다시 지은 횟수입니다. */
        uint32 getShownRebuildCount() const { return _shownRebuildCount; }

        const string& getSelectedModule() const { return _selectedModule; }
        void          selectModule( const string& name ) { _selectedModule = name; }
        /** @brief 고른 모듈의 상세를 @p outDetail 에 채웁니다. 고른 것이 없거나 새로 고침으로 사라졌으면(고름을 비운다) false 입니다. */
        [[nodiscard]] bool makeSelectedDetail( EditorModuleDetail& outDetail );
        /** @brief 모든 모듈을 빌드하는 명령(`build.compileAll`)을 부릅니다. 막혀 있으면 false 이고 빌드 상태 표시가 알린다. 빌드는 문서를 바꾸지 않아 되돌리기에 남지 않는다. */
        static bool requestBuildAll();

        // ------------------------------------------------------------------------------
        // 3) 켜고 끄기 — 미리보기를 물은 뒤 적용한다
        // ------------------------------------------------------------------------------
        /** @brief 끄면 이 창이 사라지거나 프로젝트가 없어지는 종류입니다 — 켜고 끄기 · 초기화를 막는다. */
        static bool isLocked( ModuleKind kind ) { return kind == ModuleKind::Editor || kind == ModuleKind::Game; }

        /** @brief @p moduleName 을 @p bEnabled 로 바꿀 때 함께 바뀌는 모듈을 미리 봅니다. 그래프가 깨지면 로그를 남기고 false(묻지 않는다)입니다. */
        [[nodiscard]] bool requestToggle( const string& moduleName, bool bEnabled );
        /** @brief 바꾼 뒤의 카탈로그 @p after 와 지금 해석을 견줘 미리보기를 엽니다(`requestToggle` 이 생성기 출력으로 부른다). */
        void showPreview( const string& moduleName, bool bEnabled, const ModuleCatalog& after );
        /** @brief 미리보기 중인 바꿈을 프로젝트 매니페스트에 씁니다. 성공하면 "다시 빌드" 띠가 켜진다. 성공 여부와 관계없이 미리보기를 닫는다. */
        void applyPending();
        /** @brief `applyPending` 과 같되 프로젝트 매니페스트 경로 @p path 를 받습니다(테스트가 소스 트리의 매니페스트를 고치지 않게 한다). */
        void applyPendingTo( const AbsolutePath& path );
        /** @brief 미리보기를 닫습니다(바꾸지 않는다). */
        void cancelPending() { _pendingModule.clear(); }

        bool                               hasPending() const { return _pendingModule.empty() == false; }
        const string&                      getPendingModule() const { return _pendingModule; }
        bool                               isPendingEnabled() const { return _bPendingEnabled; }
        const vector<ModuleInactiveEntry>& getNewlyInactive() const { return _listNewlyInactive; }
        const vector<string>&              getNewlyActive() const { return _listNewlyActive; }
        /** @brief 이 실행에서 매니페스트를 고쳤으면 true 입니다 — 빌드 · 다시 시작 띠를 보인다. */
        bool hasChangedSinceStart() const { return _bChangedSinceStart; }

    private:
        void               applySnapshot( ModuleCatalogSnapshot&& snapshot );
        [[nodiscard]] bool writeProjectOverride( const AbsolutePath& path );

    private:
        /// 모듈 표를 워커에서 읽는다
        EditorBackgroundJob<AbsolutePath, ModuleCatalogSnapshot> _loadJob;
        ModuleCatalog                                            _catalog;
        ModuleResolution                                         _resolution;
        vector<ModuleRow>                                        _listRow;                                   ///< `applySnapshot` 가 `_catalog` · `_resolution` 에서 만든다
        vector<const ModuleRow*>                                 _arrShownRow[SW_COUNT_OF( kArrKindOrder )]; ///< 종류마다 거른 줄(`syncShownRows`)
        string                                                   _shownFilterText;                           ///< 거른 줄을 지은 때의 검색 글
        ModuleStateFilter                                        _shownStateFilter;                          ///< 거른 줄을 지은 때의 켜짐 필터
        uint32                                                   _shownRebuildCount;
        string                                                   _loadError;
        string                                                   _selectedModule; ///< 상세 영역에 보이는 모듈(비면 상세를 그리지 않는다)
        string                                                   _pendingModule;  ///< 미리보기 중인 모듈(비면 묻지 않는다)
        int32                                                    _kindFilter;     ///< 보일 종류(`ModuleKind` 값, -1 은 전부)
        ModuleStateFilter                                        _stateFilter;
        vector<ModuleInactiveEntry>                              _listNewlyInactive;
        vector<string>                                           _listNewlyActive;
        uint8                                                    _bPendingEnabled    : 1;
        uint8                                                    _bChangedSinceStart : 1; ///< 이 실행에서 매니페스트를 고쳤다 — 빌드 · 다시 시작 띠를 보인다
        uint8                                                    _bLoaded            : 1; ///< 카탈로그를 한 번 읽었다
        uint8                                                    _bShownStale        : 1; ///< 줄이 바뀌어 거른 줄을 다시 지어야 한다
    };
} // namespace sw::editor
