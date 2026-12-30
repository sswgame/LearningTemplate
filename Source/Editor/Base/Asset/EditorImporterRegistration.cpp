#include "pch.h"

#include "Editor/Base/Asset/EditorImporterRegistration.h"

namespace sw::editor
{
    const EditorImporterRegistration* EditorImporterRegistration::findBySourceFolder( string_view sourceFolder )
    {
        if ( sourceFolder.empty() )
            return nullptr;
        using ImporterList         = NamedEntryRegistry<EditorImporterRegistration>;
        const uint32 importerCount = ImporterList::getCount();
        for ( uint32 index = 0; index < importerCount; ++index )
        {
            const EditorImporterRegistration& importer = ImporterList::getAt( index );
            if ( importer._sourceFolder == sourceFolder )
                return &importer;
        }
        return nullptr;
    }

    // 이 종류의 등록 목록 — EditorModule 이미지에 하나(확장 DLL 의 등록자도 내보낸 이 함수로 오른다).
    SW_DEFINE_REGISTRY( EditorImporterRegistration::getEntries, EditorExtensionRegistrationList, RegistrationOrder::ByOrderThenName )
} // namespace sw::editor
