#include "pch.h"

#include "Editor/Base/EditorSubsystemRegistration.h"

namespace sw::editor
{
    void EditorSubsystemRegistration::addModuleSubsystems( SubsystemCollection& scope, string_view moduleName )
    {
        using SubsystemRegistry = NamedEntryRegistry<EditorSubsystemRegistration>;
        for ( uint32 index = 0; index < SubsystemRegistry::getCount(); ++index )
        {
            const EditorSubsystemRegistration& registration = SubsystemRegistry::getAt( index );
            if ( moduleName == registration._pModuleName )
                registration._pfnAdd( registration, scope );
        }
    }

    // 이 종류의 등록 목록 — EditorModule 이미지에 하나(확장 DLL 의 등록자도 내보낸 이 함수로 오른다).
    SW_DEFINE_REGISTRY( EditorSubsystemRegistration::getEntries, EditorExtensionRegistrationList, RegistrationOrder::ByOrderThenName )
} // namespace sw::editor
