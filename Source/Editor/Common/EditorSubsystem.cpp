#include "pch.h"

#include "Editor/Common/EditorSubsystem.h"

#include "Core/Subsystem/SubsystemCollection.h"

namespace sw::editor
{
    void EditorSubsystem::resetAllToFreshEditor( const SubsystemCollection& scope )
    {
        for ( uint32 index = scope.getSubsystemCount(); index-- > 0; )
        {
            Subsystem& subsystem = scope.getSubsystem( index );
            SW_ASSERT( subsystem.getSubsystemMemoryTag() == kSubsystemMemoryTag ); // 에디터 범위의 소유물은 모두 EditorSubsystem 이다
            static_cast<EditorSubsystem&>( subsystem ).resetToFreshEditor();
        }
    }
} // namespace sw::editor
