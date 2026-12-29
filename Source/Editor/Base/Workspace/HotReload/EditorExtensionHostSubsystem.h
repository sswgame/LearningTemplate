/**
 * @file EditorExtensionHostSubsystem.h
 * @brief 확장 모듈(에디터 플러그인)이 등록 줄(`SW_EDITOR_SUBSYSTEM`)로 추가하는 에디터 서브시스템을, 모듈마다 에디터 범위에 매단 자식 범위로 세우고 모듈이 언로드되기 전에 걷습니다.
 * @details 언리얼에서 에디터가 플러그인 모듈의 `UEditorSubsystem` 파생 클래스를 찾아 만들어 주는 것에 해당한다. 확장 모듈은 에디터가 뜬 뒤에도
 *          핫 리로드로 로드되고 언로드되므로, 에디터 범위와 함께 서는 에디터 모듈의 서브시스템과 따로 둔다. 등록 목록의 세대가 바뀌면 맞추고
 *          (`syncWithRegistry`), 모듈을 내리기 전에 그 줄이 빠지면 그 자리에서 걷는다. 확장 코드는 함수 정적 싱글턴을 두지 않고
 *          `editor::EditorSubsystem::findSubsystem<T>()` 로 찾는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Editor/Base/EditorSubsystem.h"

namespace sw::editor
{
    struct EditorSubsystemRegistration;

    /**
     * @class EditorExtensionHostSubsystem
     * @brief 확장 모듈마다 자식 범위를 매달고 걷는 에디터 범위의 하위 객체입니다. 서브시스템의 순서 · 종료 · 되돌리기는 자식 범위(`SubsystemCollection::mountChildScope`)가 맡는다.
     */
    class SW_EDITOR_API EditorExtensionHostSubsystem final : public EditorSubsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "EditorExtensionHostSubsystem", MemoryTag::Editor );

        /** @brief 자식 범위를 @p scope(에디터 범위)에 매답니다. 범위는 이 객체보다 오래 삽니다. */
        explicit EditorExtensionHostSubsystem( SubsystemCollection& scope );
        ~EditorExtensionHostSubsystem() override;
        EditorExtensionHostSubsystem( const EditorExtensionHostSubsystem& )            = delete;
        EditorExtensionHostSubsystem& operator=( const EditorExtensionHostSubsystem& ) = delete;

        void resetToFreshEditor() override {} // 확장의 서브시스템은 매단 자식이라 `resetAllToFreshEditor` 가 함께 되돌린다
        /** @brief 매단 모듈의 기록을 잊습니다. 자식 범위는 에디터 범위가 먼저 걷었다(`SubsystemCollection::shutdownAll`). */
        void shutdownSubsystem() override;

        /** @brief 등록 목록과 맞춥니다. 줄이 바뀌거나 사라진 모듈의 범위를 걷고, 새 모듈은 범위를 매달아 초기화합니다. 세대가 같으면 비교 한 번으로 끝납니다. */
        void syncWithRegistry();

    private:
        /** @brief 매단 모듈 하나입니다. */
        struct MountedModule
        {
            string                                     _name;             ///< 모듈 이름(글은 사본 — 등록 줄의 글은 그 이미지와 함께 사라진다)
            vector<const EditorSubsystemRegistration*> _listRegistration; ///< 매달 때의 등록 줄. 지금 줄과 다르면 다시 매단다
        };

    private:
        SubsystemCollection&  _scope;
        vector<MountedModule> _listMounted; ///< 매단 순서. 초기화에 실패해 걷은 모듈도 남겨, 줄이 바뀌기 전에는 다시 시도하지 않는다
        uint32                _syncedGeneration;
    };
} // namespace sw::editor
