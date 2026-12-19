#include "pch.h"

#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace shaderslot
    {
        bool tryParseBindlessIndexField( string_view fieldName, BindlessIndexField& outField )
        {
            const auto isFieldOf = [fieldName]( string_view key )
            {
                const size_t keyBegin = kBindlessIndexFieldPrefix.size();
                return fieldName.size() == keyBegin + key.size() + kBindlessIndexFieldSuffix.size() && fieldName.substr( 0, keyBegin ) == kBindlessIndexFieldPrefix &&
                       fieldName.substr( keyBegin, key.size() ) == key && fieldName.substr( keyBegin + key.size() ) == kBindlessIndexFieldSuffix;
            };
            for ( const EngineTextureRole role : EnumRange<EngineTextureRole>{} )
            {
                const string_view key( getEnumName( role ) );
                if ( isFieldOf( key ) )
                {
                    outField = BindlessIndexField{ BindlessIndexField::Source::EngineTexture, static_cast<uint32>( role ), key };
                    return true;
                }
            }
            for ( const EngineStructuredBuffer buffer : EnumRange<EngineStructuredBuffer>{} )
            {
                const string_view declaredName( kEngineStructuredBufferNames[buffer] );
                const bool        bFieldOfBuffer = fieldName.size() == declaredName.size() + kBindlessIndexFieldSuffix.size() && fieldName.substr( 0, declaredName.size() ) == declaredName &&
                                            fieldName.substr( declaredName.size() ) == kBindlessIndexFieldSuffix;
                if ( bFieldOfBuffer )
                {
                    outField = BindlessIndexField{ BindlessIndexField::Source::EngineStructuredBuffer, static_cast<uint32>( buffer ), declaredName };
                    return true;
                }
            }
            return false;
        }
    } // namespace shaderslot
} // namespace sw
