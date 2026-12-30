#include "pch.h"

#include "Core/Identity/IdentityToken.h"

namespace sw
{
    IdentityToken IdentityToken::make()
    {
        return IdentityToken{ sw::make_shared<Block>() };
    }
} // namespace sw
