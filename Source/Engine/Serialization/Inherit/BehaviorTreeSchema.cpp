#include "pch.h"

#include "Engine/Serialization/Inherit/BehaviorTreeSchema.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Serialization/Inherit/DataInheritanceSchemaRegistry.h"

namespace sw
{
    DataInheritanceSchema BehaviorTreeSchema::make()
    {
        DataInheritanceSchema schema{ "BehaviorTree" };
        schema._keyAttribute = "id";
        schema._bSelfNested  = SW_TRUE;
        return schema;
    }

    SW_DATA_INHERITANCE_SCHEMA( BehaviorTree, &BehaviorTreeSchema::make );
} // namespace sw
