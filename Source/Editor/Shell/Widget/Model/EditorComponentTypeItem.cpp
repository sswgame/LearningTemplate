#include "pch.h"

#include "Editor/Shell/Widget/Model/EditorComponentTypeItem.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 메뉴에 올릴 종류를 등록 순서대로 모읍니다(`GameObjectManager::getRegisteredComponentTypeNames` 에서 `HideInMenu` 종류를 뺀다).
         * @return 엔진 서브시스템이 없으면(테스트 호스트) 빈 목록입니다.
         */
        vector<EditorComponentTypeItem> collectVisible()
        {
            const vector<hashed_string>     listType = GameObjectManager::getRegisteredComponentTypeNames();
            vector<EditorComponentTypeItem> listItem;
            if ( listType.empty() )
                return listItem;
            const TypeRegistry& registry = editor::EditorSubsystem::getSubsystem<TypeRegistry>();
            listItem.reserve( listType.size() );
            for ( const hashed_string& typeName : listType )
            {
                const TypeInfo* pTypeInfo = registry.findType( typeName );
                if ( pTypeInfo == nullptr )
                {
                    listItem.push_back( EditorComponentTypeItem{ typeName, typeName.c_str(), {}, {} } );
                    continue;
                }
                if ( pTypeInfo->isHiddenInMenu() )
                    continue;
                listItem.push_back( EditorComponentTypeItem{ typeName, pTypeInfo->getDisplayName(), pTypeInfo->getTooltip(), pTypeInfo->getCategory() } );
            }
            return listItem;
        }
    } // namespace

    void EditorComponentTypeMenu::refresh()
    {
        // 같은 세대로 한 번 모은 뒤에는 TypeRegistry 순회 · findType · 분류 글 복사를 하지 않는다. 같은 모양의 세대 키: EditorComponentIconRow 의 타입 → 줄 캐시.
        // shortcut: 세대 키 캐시를 손으로 둔다(CommonStructures 에 맞는 공용 형식이 없다), 같은 꼴이 셋째 곳에 생기면 공용 도우미로 올린다.
        const uint32 generation = TypeRegistry::getGeneration();
        if ( generation == _generation )
            return;
        _generation = generation;
        _listItem   = collectVisible();
        _mapCategorized.clear();
        for ( size_t index = 0; index < _listItem.size(); ++index )
        {
            const EditorComponentTypeItem& item = _listItem[index];
            _mapCategorized[string{ item._category.empty() ? string_view{ "General" } : item._category }].push_back( index );
        }
    }
} // namespace sw::editor
