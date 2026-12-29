/**
 * @file MaterialTestAccess.h
 * @brief 테스트가 `Material` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"
#include "Engine/System/Config/RHIBackend.h"

#if defined( SW_SHIPPING )
    #error "MaterialTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MaterialTestAccess @brief `Material` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MaterialTestAccess
    {
        static MaterialAlphaMode       getAlphaMode( const Material& self ) { return self._desc._alphaMode; }
        static bool                    syncPropertiesFromReflection( Material& self, const ShaderReflectionData& reflectionData ) { return self.syncPropertiesFromReflection( reflectionData ); }
        static bool                    ensureShaderLayout( Material& self, RHIBackend backend, const MaterialRenderInputs& inputs ) { return self.ensureShaderLayout( backend, inputs ); }
        static bool                    isShaderLayoutSynced( const Material& self, RHIBackend backend, const MaterialRenderInputs& inputs ) { return self.isShaderLayoutSynced( backend, inputs ); }
        static bool                    setParameter( Material& self, const hashed_string& name, string_view value ) { return self.setParameter( name, value ); }
        static bool                    setTextureParameter( Material& self, const hashed_string& name, uint32 shaderTextureIndex ) { return self.setTextureParameter( name, shaderTextureIndex ); }
        static bool                    resolveTextureAssets( Material& self, IRHIDevice* pRHI ) { return self.resolveTextureAssets( pRHI ); }
        static bool                    hasTextureAwaitingColorSpace( const Material& self ) { return self.hasTextureAwaitingColorSpace(); }
        static uint32                  getTextureSlotCount( const Material& self ) { return self.getTextureSlotCount(); }
        static MaterialParameterHandle findParameter( const Material& self, const hashed_string& name ) { return self.findParameter( name ); }
        static const MaterialProperty* findProperty( const Material& self, const MaterialParameterHandle& handle ) { return self.findProperty( handle ); }
        static uint64                  getRenderPropertiesHash( const Material& self ) { return self.getRenderPropertiesHash(); }
        static bool                    tryGetScalarParameter( const Material& self, const hashed_string& name, float32& outValue ) { return self.tryGetScalarParameter( name, outValue ); }
    };
} // namespace sw
