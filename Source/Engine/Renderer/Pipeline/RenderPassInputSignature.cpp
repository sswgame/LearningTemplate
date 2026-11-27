#include "pch.h"

#include "Engine/Renderer/Pipeline/RenderPassInputSignature.h"

#include "Core/Container/EnumArray.h"

#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Renderer/Pipeline/RenderPassKindInfo.h"

namespace sw
{
    namespace
    {
        /// 역할 → 셰이더 이름입니다. 순서는 RenderPassInputRole 과 같습니다.
        constexpr auto s_arrRoleName = makeKeyedEnumTable<RenderPassInputRole, const utf8*>( {
            {             RenderPassInputRole::Invalid,              "Invalid"},
            {         RenderPassInputRole::SourceColor,          "SourceColor"},
            {          RenderPassInputRole::SceneDepth,           "SceneDepth"},
            {       RenderPassInputRole::GBufferAlbedo,        "GBufferAlbedo"},
            {       RenderPassInputRole::GBufferNormal,        "GBufferNormal"},
            {           RenderPassInputRole::ShadowMap,            "ShadowMap"},
            {    RenderPassInputRole::AmbientOcclusion,     "AmbientOcclusion"},
            {         RenderPassInputRole::BloomBright,          "BloomBright"},
            {     RenderPassInputRole::GBufferMaterial,      "GBufferMaterial"},
            {      RenderPassInputRole::SceneColorCopy,       "SceneColorCopy"},
            {      RenderPassInputRole::SceneDepthCopy,       "SceneDepthCopy"},
            {            RenderPassInputRole::Velocity,             "Velocity"},
            {          RenderPassInputRole::Distortion,           "Distortion"},
            {       RenderPassInputRole::ContactShadow,        "ContactShadow"},
            {   RenderPassInputRole::GBufferCustomData,    "GBufferCustomData"},
            {      RenderPassInputRole::LocalShadowMap,       "LocalShadowMap"},
            { RenderPassInputRole::VelocityNeighborMax,  "VelocityNeighborMax"},
            {            RenderPassInputRole::DBufferA,             "DBufferA"},
            {            RenderPassInputRole::DBufferB,             "DBufferB"},
            {            RenderPassInputRole::DBufferC,             "DBufferC"},
            {           RenderPassInputRole::SkyClouds,            "SkyClouds"},
            {    RenderPassInputRole::SkyTransmittance,     "SkyTransmittance"},
            {             RenderPassInputRole::SkyView,              "SkyView"},
            {RenderPassInputRole::SkyAerialPerspective, "SkyAerialPerspective"},
            {         RenderPassInputRole::CloudShadow,          "CloudShadow"},
            {           RenderPassInputRole::FogVolume,            "FogVolume"},
        } );

        /// 이름이 곧 역할인 첨부입니다. 파이프라인이 이 이름을 쓰면 그 역할로 걸립니다.
        struct FixedRoleName
        {
            const utf8*         _pName;
            RenderPassInputRole _role;
        };
        constexpr FixedRoleName s_arrFixedRoleName[] = {
            {          "GBufferAlbedo",        RenderPassInputRole::GBufferAlbedo},
            {          "GBufferNormal",        RenderPassInputRole::GBufferNormal},
            {        "GBufferMaterial",      RenderPassInputRole::GBufferMaterial},
            {      "GBufferCustomData",    RenderPassInputRole::GBufferCustomData},
            {                "AOColor",     RenderPassInputRole::AmbientOcclusion},
            {            "BloomBright",          RenderPassInputRole::BloomBright},
            {         "SceneColorCopy",       RenderPassInputRole::SceneColorCopy},
            {         "SceneDepthCopy",       RenderPassInputRole::SceneDepthCopy},
            {          "SceneVelocity",             RenderPassInputRole::Velocity},
            {        "SceneDistortion",           RenderPassInputRole::Distortion},
            {      "ContactShadowMask",        RenderPassInputRole::ContactShadow},
            {    "VelocityNeighborMax",  RenderPassInputRole::VelocityNeighborMax},
            {               "DBufferA",             RenderPassInputRole::DBufferA},
            {               "DBufferB",             RenderPassInputRole::DBufferB},
            {               "DBufferC",             RenderPassInputRole::DBufferC},
            {          "SkyCloudColor",            RenderPassInputRole::SkyClouds},
            {    "SkyTransmittanceLUT",     RenderPassInputRole::SkyTransmittance},
            {             "SkyViewLUT",              RenderPassInputRole::SkyView},
            {"SkyAerialPerspectiveLUT", RenderPassInputRole::SkyAerialPerspective},
            {         "CloudShadowMap",          RenderPassInputRole::CloudShadow},
            {              "FogVolume",            RenderPassInputRole::FogVolume},
        };
    } // namespace

    const utf8* getRenderPassInputRoleName( RenderPassInputRole role )
    {
        return role < RenderPassInputRole::Count ? s_arrRoleName[role] : s_arrRoleName[RenderPassInputRole::Invalid];
    }

    bool tryParseRenderPassInputRole( string_view roleName, RenderPassInputRole& outRole )
    {
        for ( uint32 index = static_cast<uint32>( RenderPassInputRole::SourceColor ); index < static_cast<uint32>( RenderPassInputRole::Count ); ++index )
        {
            if ( roleName == s_arrRoleName[static_cast<RenderPassInputRole>( index )] )
            {
                outRole = static_cast<RenderPassInputRole>( index );
                return true;
            }
        }
        return false;
    }

    bool tryParseRoleIndexVariable( string_view variableName, RenderPassInputRole& outRole )
    {
        static constexpr string_view kPrefix = "g_";
        static constexpr string_view kSuffix = "Index";
        const bool                   bShaped = variableName.size() > kPrefix.size() + kSuffix.size() && variableName.substr( 0, kPrefix.size() ) == kPrefix &&
                             variableName.substr( variableName.size() - kSuffix.size() ) == kSuffix;
        return bShaped && tryParseRenderPassInputRole( variableName.substr( kPrefix.size(), variableName.size() - kPrefix.size() - kSuffix.size() ), outRole );
    }

    RenderPassInputRole resolveRenderPassInputRole( string_view attachmentName, bool bDepthFormat, string_view declaredRole )
    {
        RenderPassInputRole declared{ RenderPassInputRole::Invalid };
        if ( declaredRole.empty() == false && tryParseRenderPassInputRole( declaredRole, declared ) )
            return declared;
        for ( const FixedRoleName& fixed : s_arrFixedRoleName )
        {
            if ( attachmentName == fixed._pName )
                return fixed._role;
        }
        return bDepthFormat ? RenderPassInputRole::SceneDepth : RenderPassInputRole::SourceColor;
    }

    bool RenderPassInputSignature::hasRole( RenderPassInputRole role ) const
    {
        for ( uint32 index = 0; index < _requiredCount; ++index )
        {
            if ( _arrRequired[index] == role )
                return true;
        }
        for ( uint32 index = 0; index < _optionalCount; ++index )
        {
            if ( _arrOptional[index] == role )
                return true;
        }
        return false;
    }

    const RenderPassInputSignature* RenderPassInputSignature::find( RenderPassKind type )
    {
        const RenderPassKindInfo& info = RenderPassKindInfo::find( type );
        return info.hasInputContract() ? &info.getInputContract() : nullptr;
    }
} // namespace sw
