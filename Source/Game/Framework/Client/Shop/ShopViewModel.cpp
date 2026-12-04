#include "pch.h"

#include "Game/Framework/Client/Shop/ShopViewModel.h"

namespace sw
{
    ShopViewModel::ShopViewModel()
        : UIViewModel{}
    {
    }

    ShopViewModel::~ShopViewModel() = default;

    const TypeInfo* ShopViewModel::getTypeInfo() const
    {
        return StaticType();
    }
} // namespace sw
