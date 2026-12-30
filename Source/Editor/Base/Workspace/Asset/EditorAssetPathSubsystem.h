/**
 * @file EditorAssetPathSubsystem.h
 * @brief 에디터가 메모리에 든 에셋 경로를 맡습니다 — 포커스 에셋과, 에셋을 옮긴 뒤 옛 id 를 든 곳을 새 id 로 고치는 일. 에디터 범위가 소유합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Base/EditorSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Component;
    class Scene;
} // namespace sw

namespace sw::editor
{
    class EditorSceneSessionSubsystem;
    class EditorSelectionSubsystem;

    /**
     * @struct EditorAssetMoveEvent
     * @brief 에셋 옮김 알림 한 번의 내용입니다(`EditorAssetPathSubsystem::notifyAssetsMoved`).
     * @details 글을 고친 참조 파일 목록도 함께 온다. 깨끗하게 열린 참조 문서는 다시 읽어야 다음 저장에서 옛 id 로 덮어쓰지 않는다.
     *          언리얼은 이름을 바꿀 때 로드된 참조자를 메모리에서 고치지만, 이 엔진은 문서마다 메모리 꼴이 달라 다시 읽기가 그 자리다.
     */
    struct EditorAssetMoveEvent
    {
        /** @brief 에셋 하나의 옮김(옛 id → 새 id)입니다. 두 id 를 한 칸에 두어 평행 목록의 길이가 어긋날 수 없다. */
        struct IDMove
        {
            string _oldID;
            string _newID;
        };

        vector<IDMove> _listMove;        ///< 옮기기마다 옛 · 새 에셋 id
        vector<string> _listRewrittenID; ///< 글을 고친 참조 파일(옮긴 뒤의 id — 함께 옮긴 참조자는 새 id)
    };
    /** @brief 에셋 옮김 알림입니다(`EditorAssetPathSubsystem::notifyAssetsMoved`). */
    using EditorAssetsMovedDelegate = Delegate<void( const EditorAssetMoveEvent& )>;

    /**
     * @class EditorAssetPathSubsystem
     * @brief 포커스 에셋과 에셋 옮김 알림을 관리합니다. 에디터 범위가 소유합니다.
     */
    REFLECT( DevReflect )
    class SW_EDITOR_API EditorAssetPathSubsystem final : public EditorSubsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 포커스를 따라 고를 메인 선택 @p selection 과, 옮긴 씬 파일의 기준을 다시 적을 씬 세션 @p sceneSession 을 받습니다. */
        EditorAssetPathSubsystem( EditorSelectionSubsystem& selection, EditorSceneSessionSubsystem& sceneSession );

        SW_SUBSYSTEM_NAME( "EditorAssetPathSubsystem", MemoryTag::Editor );
        void                    resetToFreshEditor() override { _focusedAssetPath.clear(); }
        span<const utf8* const> getSubsystemDependencies() const override;

        /** @brief 문서 패널이 열 에셋의 id 입니다. 없으면 빈 글입니다. */
        const string& getFocusedAssetPath() const { return _focusedAssetPath; }
        /** @brief 포커스 에셋을 바꾸고, 비지 않았으면 메인 선택에서 고릅니다. */
        void setFocusedAssetPath( const utf8* pPath );
        /**
         * @brief 에셋을 옮겼다고 알립니다(`EditorAssetFileCommands::applyAssetMoves` 가 성공 때 한 번).
         * @details 포커스 경로 · 메인 선택과 미리보기 선택의 에셋 · 활성 씬의 소스 경로를 고치고, 구독한 쪽(열린 문서 패널 — 경로를 고치고 깨끗한 참조 문서는 다시 읽는다)에 알린다(감사 P0-4).
         *          열린 문서 · 씬의 경로도 함께 갱신해 다음 저장이 원래 위치에 파일을 다시 만들거나 옮긴 문서의 편집을 놓치지 않게 한다.
         */
        void notifyAssetsMoved( const EditorAssetMoveEvent& event );
        /** @brief 에셋 옮김 알림입니다. */
        MulticastDelegate<void( const EditorAssetMoveEvent& )>& getAssetsMovedDelegate() { return _assetsMoved; }

    private:
        /**
         * @brief @p component 의 에셋 경로 칸(`AssetRef<T>` · `DataPath` 와 그 시퀀스, 상속 칸 포함)이 @p mapOldToNew 의 옛 id 면 새 id 로 바꿉니다(감사 P0-4).
         * @details 옮김 맵(옛 id → 새 id)으로 메모리의 참조를 고친다 — 언리얼 "Fix Up Redirectors" 가 로드된 참조자를 고치는 자리다.
         *          바꾼 칸 이름을 @p outListChanged 끝에 더한다 — 부른 쪽이 `onPropertyChanged` 로 알린다(자원을 다시 잡는다). 이 함수는 알리지 않는다.
         * @return 바꾼 값 수입니다(시퀀스는 원소마다).
         */
        FUNCTION( TestCallable )
        static uint32 remapComponentAssetPaths( Component& component, const unordered_map<string, string>& mapOldToNew, vector<hashed_string>& outListChanged );
        /**
         * @brief @p scene 의 조립 기록(`Scene::remapAssetPaths` — 부모 씬 · 인스턴스 씬 · 씬 오브젝트 프리팹), 모든 오브젝트 컴포넌트(`remapComponentAssetPaths` + `onPropertyChanged`),
         *        중첩 프리팹 부품의 프리팹 경로를 고칩니다. 바꾼 참조 수입니다.
         * @details 씬을 다시 읽지 않는다 — 되돌리기 · 선택 · 플레이 상태가 그대로다. 디스크의 씬 글은 `applyAssetMoves` 가 같은 묶음으로 이미 고쳤으므로
         *          메모리를 디스크에 맞출 뿐이라 씬을 dirty 로 만들지 않는다(언리얼은 고친 참조자를 dirty 로 표시해 저장을 요구한다 — 거기서는 디스크를 아직 고치지 않았다).
         */
        FUNCTION( TestCallable )
        static uint32 remapSceneAssetPaths( Scene& scene, const unordered_map<string, string>& mapOldToNew );

    private:
        EditorSelectionSubsystem&                              _selection;
        EditorSceneSessionSubsystem&                           _sceneSession;
        string                                                 _focusedAssetPath;
        MulticastDelegate<void( const EditorAssetMoveEvent& )> _assetsMoved; ///< `notifyAssetsMoved`
    };
} // namespace sw::editor
