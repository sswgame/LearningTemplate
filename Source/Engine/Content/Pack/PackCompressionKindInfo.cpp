#include "pch.h"

#include "Engine/Content/Pack/PackCompressionKindInfo.h"

#include "Core/Compression/CompressionCodecRegistrySubsystem.h"

namespace sw
{
    bool PackCompressionKindInfo::findCodecType( PackCompressionKind packType, CompressionCodecKind& outCodecType )
    {
        for ( const CodecMapping& mapping : kArrCodecMapping )
        {
            if ( mapping._packType != packType )
                continue;
            outCodecType = mapping._codecType;
            return true;
        }
        return false;
    }

    ICompressionCodec* PackCompressionKindInfo::findCodec( PackCompressionKind packType )
    {
        CompressionCodecKind codecType{ CompressionCodecKind::None };
        if ( findCodecType( packType, codecType ) == false )
            return nullptr;

        CompressionCodecRegistrySubsystem* pActive = CompressionCodecRegistrySubsystem::getActive();
        return pActive != nullptr ? pActive->getCodec( codecType ) : nullptr;
    }
} // namespace sw
