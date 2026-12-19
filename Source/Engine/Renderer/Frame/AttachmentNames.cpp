#include "pch.h"

#include "Engine/Renderer/Frame/AttachmentNames.h"

#include "Engine/Renderer/Pipeline/RenderPassInputSignature.h"

namespace sw
{
    EnumArray<EngineTextureRole, hashed_string> AttachmentNames::makeEngineTextureNames()
    {
        EnumArray<EngineTextureRole, hashed_string> arrName{};
        for ( const EngineTextureRole role : EnumRange<EngineTextureRole>{} )
        {
            arrName[role] = hashed_string( getEngineTextureRoleName( role ) );
        }
        return arrName;
    }
} // namespace sw
