/**
 * @file BoneHierarchyViewModel.h
 * @brief 본 계층 팝업의 ViewModel — 고른 오브젝트의 자식 오브젝트 · 씬 컴포넌트 계층을 앞 순서(pre-order) 줄로 펴서 모읍니다(`gather`). ImGui 를 모릅니다(`docs/agents/EditorUI.md` MVVM 계약).
 * @details 보기 전용이라 데이터를 고치는 명령이 없다. 펼침은 이 ViewModel 이 들고 접힌 노드의 아래 줄은 펴지 않는다 — View 는 보이는 줄만 그린다(`docs/agents/EditorUI.md` "트리와 긴 목록").
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class GameObject;
    class SceneComponent;
} // namespace sw

namespace sw::editor
{
    /** @brief 팝업이 그릴 내용의 종류입니다. */
    ENUM()
    enum class BoneHierarchyContent : uint8
    {
        NothingSelected = 0, ///< 고른 오브젝트가 없다(인스펙터와 같은 안내 `EdCommon.NothingSelected`)
        NoActiveScene,       ///< 편집 중인 씬이 없다
        ObjectNotFound,      ///< 고른 오브젝트를 활성 씬에서 찾지 못했다
        Tree,                ///< 줄이 있다
    };

    /** @brief 계층 한 줄입니다(값만). 오브젝트 줄은 펼칠 수 있고, 컴포넌트 줄은 잎이다. */
    struct BoneHierarchyRow
    {
        string _name{};
        uint64 _id{ 0 };                  ///< 오브젝트 id 또는 컴포넌트 id(트리 노드 id)
        uint32 _depth{ 0 };               ///< 오브젝트 깊이(고른 오브젝트가 0, 그 컴포넌트 · 자식이 1)
        uint8  _bComponent{ SW_FALSE };   ///< 씬 컴포넌트 줄이다
        uint8  _bHasChildren{ SW_FALSE }; ///< 오브젝트 줄에 아래 줄(컴포넌트 · 자식)이 있다
        uint8  _bExpanded{ SW_FALSE };    ///< 오브젝트 줄이 펼쳐져 있다
    };

    /** @brief 본 계층 팝업이 한 프레임 그릴 값입니다. 포인터 · 참조를 두지 않는다(MVVM 계약). */
    struct BoneHierarchyViewState
    {
        BoneHierarchyContent     _content{ BoneHierarchyContent::NothingSelected };
        string                   _selectedName{};
        vector<BoneHierarchyRow> _listRow{};
    };

    /** @brief 본 계층 팝업의 ViewModel 입니다. 접은 오브젝트와, 마지막으로 줄을 편 오브젝트 · 구조 세대를 든다. */
    class BoneHierarchyViewModel
    {
    public:
        /** @brief 고른 오브젝트의 계층 줄을 @p outState 에 채웁니다. 고른 오브젝트와 씬 구조 세대가 지난번과 같으면 줄은 그대로 둔다. */
        void gather( BoneHierarchyViewState& outState );
        /** @brief 오브젝트 @p objectID 를 펼치거나 접습니다(처음은 펼침). 다음 `gather` 가 줄을 다시 폅니다. */
        void setExpanded( uint64 objectID, bool bExpanded );

    private:
        /** @brief 오브젝트 @p object 와, 펼쳐져 있으면 그 아래(주 씬 컴포넌트 계층, 자식 오브젝트)를 @p depth 에서 줄로 붙입니다. */
        void collectObjectRows( const GameObject& object, uint32 depth, vector<BoneHierarchyRow>& outListRow ) const;
        /** @brief 씬 컴포넌트 @p component 와 그 자식들을 @p depth 의 잎 줄로 붙입니다. */
        static void collectComponentRows( const SceneComponent& component, uint32 depth, vector<BoneHierarchyRow>& outListRow );

    private:
        vector<uint64> _listCollapsedObjectID{};
        uint64         _gatheredObjectID{ 0 };   ///< 줄을 편 오브젝트(0 이면 편 줄이 없다)
        uint64         _gatheredGeneration{ 0 }; ///< 그때의 `GameObjectManager::getStructureGeneration`
    };
} // namespace sw::editor
