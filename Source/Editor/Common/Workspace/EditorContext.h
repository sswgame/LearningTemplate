#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Common/EditorExports.h"
#include "Editor/Common/EditorSubsystem.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

namespace sw::editor
{
    class EditorDockLayout;
    struct EditorIconGlyphTable;
    struct EditorComponentIconTable;
    struct EditorDefaultAssets;
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @class EditorContext
     * @brief 에디터의 중앙 컨텍스트입니다. 에디터 셸(ImGuiEditor)이 직접 만들고 파괴합니다.
     * @details 에디터 범위(`SubsystemCollection`)를 가지고, 하위 객체(선택, 패널, 뷰 렌더 타깃, 플레이 세션, 테마 등)를 만들어 그 범위에 넣는 얇은 껍데기다.
     *          상태는 하위 객체가 가지고 있고, 컨텍스트에는 범위와 생명 주기 처리만 있다. 언리얼의 `UEditorEngine` 이 `UEditorSubsystem` 컬렉션을
     *          보관하는 것에 해당한다.
     */
    class SW_EDITOR_API EditorContext
    {
    public:
        /** @brief 범위에 하위 객체를 넣는 조립점입니다(`initialize` 가 범위를 세우기 전에 부른다). */
        using SubsystemInstaller = void ( * )( SubsystemCollection& scope, EditorContext& context );

        EditorContext();
        ~EditorContext();

        /**
         * @brief 에디터 서브시스템들을 만들고 초기화합니다.
         * @param install 범위에 하위 객체를 넣는 조립점(`EditorBuiltinSubsystems::install`)입니다. 어느 하위 객체가 있는지는 컨텍스트가 아니라 셸 층이 정한다.
         * @param toolDefaults 에디터 도구 시드 — 셸(ImGuiEditor)이 소유하고 이 컨텍스트보다 오래 산다. 서브시스템을 세우기 전에 범위에 빌려 건다(`getEditorToolDefaults`).
         * @param iconGlyphs · componentIcons 아이콘 표 둘 — 셸이 소유하고 같은 길로 빌려 건다(`EditorIconGlyphTable::findPublishedGlyph` · `getComponentIconTable`).
         * @param defaultAssets 에디터 기본 에셋 표 — 셸이 소유하고 같은 길로 빌려 건다(`editor::getSubsystem<const EditorDefaultAssets>()`).
         */
        void initialize( EditorToolDefaults& toolDefaults, EditorIconGlyphTable& iconGlyphs, const EditorComponentIconTable& componentIcons, const EditorDefaultAssets& defaultAssets, SubsystemInstaller install );
        /** @brief 에디터 서브시스템들을 정리하고 해제합니다. */
        void shutdown();

        /**
         * @brief 활성 에디터 컨텍스트를 설정합니다. 그 컨텍스트의 범위가 지금 에디터 범위가 되고, `editor::findSubsystem<T>()` 가 거기서 찾습니다.
         * @details 컨텍스트 자신도 이 창구로 찾는다(컨텍스트가 자기 범위에 자신을 등록한다). 컨텍스트가 있어야 도는 곳(그리기 · 패널 · 팝업 · 명령)은
         *          `editor::getSubsystem<EditorContext>()`(참조, 부재면 모든 구성에서 오류 로그 후 멈춤), 없는 채로 계속하는 정상 경로(종료 정리 · 컨텍스트 없이 도는 테스트 · 감시 값)는
         *          `editor::findSubsystem<EditorContext>()` 다. 옛 `EditorContext::get()` 은 지웠다(결정 5-11).
         */
        static void setActive( EditorContext* pContext );

        /**
         * @brief 에디터 범위의 하위 객체 @p T 입니다(`EditorSelectionSubsystem`, `EditorWorkspaceSubsystem`, `EditorPanelRegistrySubsystem`, `IEditorPanelSubsystem` 등). `initialize` 뒤에는 늘 있습니다.
         * @details 언리얼의 `GEditor->GetEditorSubsystem<T>()` 에 해당한다. 하위 객체마다 포인터나 접근자를 두지 않고 범위가 타입으로 찾는다.
         *          `initialize` 전이나 `shutdown` 뒤에 부르면 부른 쪽의 잘못이므로 모든 구성에서 오류 로그를 남기고 멈춘다(`SubsystemCollection::get` 의 `SW_ASSERT` 는
         *          Release 에서 사라져 널 참조가 되므로 쓰지 않는다). 없을 수 있는 곳에서는 `findSubsystem` 을 쓴다.
         *          조회는 하위 객체 수만큼의 선형 검색이므로, 프레임마다 자주 부르는 곳은 한 번 얻은 참조를 보관한다.
         */
        template <class T>
        T& getSubsystem() const
        {
            static_assert( kIsAccessorOnlySubsystem<T> == false, "this subsystem has several instances - use its named accessor (e.g. getMainSceneSelection / getFocusedSelection)" );
            T* pFound = _scope.find<T>();
            if ( pFound == nullptr )
                ::sw::internal::reportMissingRequiredSubsystem( SW_FUNCTION_SIGNATURE );
            return *pFound;
        }
        /** @brief 에디터 범위의 하위 객체 @p T 입니다. 없으면 nullptr 입니다. */
        template <class T>
        T* findSubsystem() const
        {
            static_assert( kIsAccessorOnlySubsystem<T> == false, "this subsystem has several instances - use its named accessor (e.g. getMainSceneSelection / getFocusedSelection)" );
            return _scope.find<T>();
        }
        /** @brief 하위 객체 @p TSubsystem 을 범위에 만듭니다(조립점이 부른다). 범위에 바로 넣지 않고 이것으로 넣어야 되돌리기(`resetToFreshEditor`)가 빠짐없이 돈다. */
        template <class TSubsystem, typename... TArgs>
        TSubsystem& emplaceSubsystem( TArgs&&... args )
        {
            static_assert( std::is_base_of_v<EditorSubsystem, TSubsystem>, "EditorContext owns EditorSubsystem only" );
            TSubsystem& subsystem = _scope.emplaceSubsystem<TSubsystem>( std::forward<TArgs>( args )... );
            _listSubsystem.push_back( &subsystem );
            return subsystem;
        }
        /** @brief 모든 하위 객체(확장이 기여한 것 포함)를 새로 띄운 에디터와 같은 자리로 되돌립니다(`EditorSubsystem::resetToFreshEditor`, 넣은 순서의 역순 — 상태 저장소가 마지막). */
        void resetToFreshEditor();
        /** @brief 셸이 도킹 레이아웃을 알립니다. 범위에 소유권 없이 등록하므로 `findSubsystem<EditorDockLayout>()` 로 찾습니다. 종료할 때는 nullptr 을 넘깁니다. */
        void setDockLayout( EditorDockLayout* pDockLayout );

    private:
        /** @brief 에디터 범위입니다. 하위 객체(`EditorSubsystem`)를 소유하고 타입으로 찾게 하며, 선언된 의존 순서로 초기화하고 역순으로 종료하고 소멸합니다. `getSubsystem<T>()` 가 여기서 찾습니다. */
        SubsystemCollection      _scope;
        vector<EditorSubsystem*> _listSubsystem; ///< 범위가 소유한 하위 객체(넣은 순서, 빌림 — `shutdown` 이 비운다)
    };
} // namespace sw::editor
