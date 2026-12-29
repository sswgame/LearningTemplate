#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace shaderslot
    {
        bool BindlessIndexField::tryParse( string_view fieldName, BindlessIndexField& outField )
        {
            // 필드 이름은 prefix + key + suffix 다(텍스처 역할은 prefix 가 있고, 구조 버퍼는 선언 이름 + suffix 뿐이다).
            const auto isFieldOf = [fieldName]( string_view prefix, string_view key )
            {
                return fieldName.size() == prefix.size() + key.size() + kBindlessIndexFieldSuffix.size() && fieldName.substr( 0, prefix.size() ) == prefix &&
                       fieldName.substr( prefix.size(), key.size() ) == key && fieldName.substr( prefix.size() + key.size() ) == kBindlessIndexFieldSuffix;
            };
            EngineTextureRole role{};
            if ( EnumRange<EngineTextureRole>::tryGetEnumIf( [&isFieldOf]( EngineTextureRole candidate )
            { return isFieldOf( kBindlessIndexFieldPrefix, string_view( EnumNameCache::getEnumName( candidate ) ) ); }, role ) )
            {
                outField = BindlessIndexField{ BindlessIndexField::Source::EngineTexture, static_cast<uint32>( role ) };
                return true;
            }
            EngineStructuredBuffer buffer{};
            if ( EnumRange<EngineStructuredBuffer>::tryGetEnumIf( [&isFieldOf]( EngineStructuredBuffer candidate )
            { return isFieldOf( string_view{}, string_view( kArrEngineStructuredBufferName[candidate] ) ); }, buffer ) )
            {
                outField = BindlessIndexField{ BindlessIndexField::Source::EngineStructuredBuffer, static_cast<uint32>( buffer ) };
                return true;
            }
            return false;
        }
    } // namespace shaderslot
} // namespace sw
