#include "pch.h"

#include "GameFramework/Client/Inventory/InventoryViewModel.h"

namespace sw
{
    InventoryViewModel::InventoryViewModel()
        : UIViewModel{}
    {
    }

    InventoryViewModel::~InventoryViewModel() = default;

    const TypeInfo* InventoryViewModel::getTypeInfo() const
    {
        return StaticType();
    }
} // namespace sw
