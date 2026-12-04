#include "pch.h"

#include "Editor/Common/Widgets/Model/EditorComponentTypeItem.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw::editor
{
    vector<EditorComponentTypeItem> EditorComponentTypeItem::collectVisible()
    {
        const vector<hashed_string>     listType = GameObjectManager::getRegisteredComponentTypeNames();
        vector<EditorComponentTypeItem> listItem;
        if ( listType.empty() )
            return listItem;
        const TypeRegistry& registry = editor::getSubsystem<TypeRegistry>();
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
} // namespace sw::editor
