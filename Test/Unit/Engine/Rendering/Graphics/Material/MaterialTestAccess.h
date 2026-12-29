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

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "MaterialTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MaterialTestAccess @brief `Material` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MaterialTestAccess
    {
        static constexpr const utf8* kFindPropertyByHandle = "findPropertyByHandle";

        static constexpr const utf8* kDescField = "_desc";
        static constexpr const utf8* kSyncPropertiesFromReflection = "syncPropertiesFromReflection";
        static constexpr const utf8* kEnsureShaderLayout = "ensureShaderLayout";
        static constexpr const utf8* kIsShaderLayoutSynced = "isShaderLayoutSynced";
        static constexpr const utf8* kSetParameter = "setParameter";
        static constexpr const utf8* kSetTextureParameter = "setTextureParameter";
        static constexpr const utf8* kResolveTextureAssets = "resolveTextureAssets";
        static constexpr const utf8* kHasTextureAwaitingColorSpace = "hasTextureAwaitingColorSpace";
        static constexpr const utf8* kGetTextureSlotCount = "getTextureSlotCount";
        static constexpr const utf8* kFindParameter = "findParameter";
        static constexpr const utf8* kGetRenderPropertiesHash = "getRenderPropertiesHash";
        static constexpr const utf8* kTryGetScalarParameter = "tryGetScalarParameter";

        static MaterialAlphaMode       getAlphaMode( const Material& self ) { return test::ReflectedFieldRead::readReference<MaterialDef>( self, kDescField )._alphaMode; }
        static bool                    syncPropertiesFromReflection( Material& self, const ShaderReflectionData& reflectionData ) { return test::ReflectedMethod<bool( const ShaderReflectionData& )>::call( self, kSyncPropertiesFromReflection, reflectionData ); }
        static bool                    ensureShaderLayout( Material& self, RHIBackend backend, const MaterialRenderInputs& inputs ) { return test::ReflectedMethod<bool( RHIBackend, const MaterialRenderInputs& )>::call( self, kEnsureShaderLayout, backend, inputs ); }
        static bool                    isShaderLayoutSynced( const Material& self, RHIBackend backend, const MaterialRenderInputs& inputs ) { return test::ReflectedMethod<bool( RHIBackend, const MaterialRenderInputs& )>::call( self, kIsShaderLayoutSynced, backend, inputs ); }
        static bool                    setParameter( Material& self, const hashed_string& name, string_view value ) { return test::ReflectedMethod<bool( const hashed_string&, string_view )>::call( self, kSetParameter, name, value ); }
        static bool                    setTextureParameter( Material& self, const hashed_string& name, uint32 shaderTextureIndex ) { return test::ReflectedMethod<bool( const hashed_string&, uint32 )>::call( self, kSetTextureParameter, name, shaderTextureIndex ); }
        static bool                    resolveTextureAssets( Material& self, IRHIDevice* pRHI ) { return test::ReflectedMethod<bool( IRHIDevice* )>::call( self, kResolveTextureAssets, pRHI ); }
        static bool                    hasTextureAwaitingColorSpace( const Material& self ) { return test::ReflectedMethod<bool()>::call( self, kHasTextureAwaitingColorSpace ); }
        static uint32                  getTextureSlotCount( const Material& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetTextureSlotCount ); }
        static MaterialParameterHandle findParameter( const Material& self, const hashed_string& name ) { return test::ReflectedMethod<MaterialParameterHandle( const hashed_string& )>::call( self, kFindParameter, name ); }
        static const MaterialProperty* findProperty( const Material& self, const MaterialParameterHandle& handle ) { return test::ReflectedMethod<const MaterialProperty*( const MaterialParameterHandle& )>::call( self, kFindPropertyByHandle, handle ); }
        static uint64                  getRenderPropertiesHash( const Material& self ) { return test::ReflectedMethod<uint64()>::call( self, kGetRenderPropertiesHash ); }
        static bool                    tryGetScalarParameter( const Material& self, const hashed_string& name, float32& outValue ) { return test::ReflectedMethod<bool( const hashed_string&, float32& )>::call( self, kTryGetScalarParameter, name, outValue ); }
    };
} // namespace sw
