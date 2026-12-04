#include "pch.h"

#include "Game/Framework/Client/Inventory/InventoryViewModel.h"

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
