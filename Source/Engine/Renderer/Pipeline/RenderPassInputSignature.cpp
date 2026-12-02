#include "pch.h"

#include "Engine/Renderer/Pipeline/RenderPassInputSignature.h"

#include "Core/Container/EnumArray.h"

#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Renderer/Pipeline/RenderPassKindInfo.h"

namespace sw
{
    namespace
    {
        /// 칸 역할마다 파이프라인 첨부가 맡을 수 있는지입니다. 줄마다 열거자를 적어(makeKeyedEnumTable) 새 칸을 더하면 여기서 정하게 한다.
        /// false 인 칸은 프레임이 스스로 건다(쿠키 아틀라스 · 노출 · 그레이딩 LUT · 먼지 마스크 · 표면 변형 · 비 가림).
        constexpr auto s_arrAttachmentRole = makeKeyedEnumTable<EngineTextureRole, bool>( {
            {           EngineTextureRole::ShadowMap,  true},
            {         EngineTextureRole::SourceColor,  true},
            {       EngineTextureRole::GBufferAlbedo,  true},
            {    EngineTextureRole::AmbientOcclusion,  true},
            {      EngineTextureRole::SceneColorCopy,  true},
            {      EngineTextureRole::SceneDepthCopy,  true},
            {       EngineTextureRole::GBufferNormal,  true},
            {         EngineTextureRole::BloomBright,  true},
            {          EngineTextureRole::SceneDepth,  true},
            {     EngineTextureRole::GBufferMaterial,  true},
            {    EngineTextureRole::LightCookieAtlas, false},
            {        EngineTextureRole::AutoExposure, false},
            {            EngineTextureRole::Velocity,  true},
            {          EngineTextureRole::Distortion,  true},
            {     EngineTextureRole::ColorGradingLUT, false},
            {       EngineTextureRole::BloomDirtMask, false},
            {       EngineTextureRole::ContactShadow,  true},
            {   EngineTextureRole::GBufferCustomData,  true},
            {       EngineTextureRole::SurfaceDeform, false},
            {      EngineTextureRole::LocalShadowMap,  true},
            {EngineTextureRole::ColorGradingLUTBlend, false},
            { EngineTextureRole::VelocityNeighborMax,  true},
            {            EngineTextureRole::DBufferA,  true},
            {            EngineTextureRole::DBufferB,  true},
            {            EngineTextureRole::DBufferC,  true},
            {           EngineTextureRole::SkyClouds,  true},
            {       EngineTextureRole::RainOcclusion, false},
            {    EngineTextureRole::SkyTransmittance,  true},
            {             EngineTextureRole::SkyView,  true},
            {EngineTextureRole::SkyAerialPerspective,  true},
            {         EngineTextureRole::CloudShadow,  true},
            {           EngineTextureRole::FogVolume,  true},
        } );

        /// 이름이 곧 역할인 첨부입니다. 파이프라인이 이 이름을 쓰면 그 역할로 걸립니다.
        struct FixedRoleName
        {
            const utf8*       _pName;
            EngineTextureRole _role;
        };
        constexpr FixedRoleName s_arrFixedRoleName[] = {
            {          "GBufferAlbedo",        EngineTextureRole::GBufferAlbedo},
            {          "GBufferNormal",        EngineTextureRole::GBufferNormal},
            {        "GBufferMaterial",      EngineTextureRole::GBufferMaterial},
            {      "GBufferCustomData",    EngineTextureRole::GBufferCustomData},
            {                "AOColor",     EngineTextureRole::AmbientOcclusion},
            {            "BloomBright",          EngineTextureRole::BloomBright},
            {         "SceneColorCopy",       EngineTextureRole::SceneColorCopy},
            {         "SceneDepthCopy",       EngineTextureRole::SceneDepthCopy},
            {          "SceneVelocity",             EngineTextureRole::Velocity},
            {        "SceneDistortion",           EngineTextureRole::Distortion},
            {      "ContactShadowMask",        EngineTextureRole::ContactShadow},
            {    "VelocityNeighborMax",  EngineTextureRole::VelocityNeighborMax},
            {               "DBufferA",             EngineTextureRole::DBufferA},
            {               "DBufferB",             EngineTextureRole::DBufferB},
            {               "DBufferC",             EngineTextureRole::DBufferC},
            {          "SkyCloudColor",            EngineTextureRole::SkyClouds},
            {    "SkyTransmittanceLUT",     EngineTextureRole::SkyTransmittance},
            {             "SkyViewLUT",              EngineTextureRole::SkyView},
            {"SkyAerialPerspectiveLUT", EngineTextureRole::SkyAerialPerspective},
            {         "CloudShadowMap",          EngineTextureRole::CloudShadow},
            {              "FogVolume",            EngineTextureRole::FogVolume},
        };
    } // namespace

    const utf8* getEngineTextureRoleName( EngineTextureRole role )
    {
        return role < EngineTextureRole::Count ? shaderslot::emulated::kEngineTextureNames[role] : "Invalid";
    }

    bool tryParseAttachmentRole( string_view roleName, EngineTextureRole& outRole )
    {
        for ( const EngineTextureRole role : EnumRange<EngineTextureRole>{} )
        {
            if ( s_arrAttachmentRole[role] && roleName == shaderslot::emulated::kEngineTextureNames[role] )
            {
                outRole = role;
                return true;
            }
        }
        return false;
    }

    bool tryParseRoleIndexVariable( string_view variableName, EngineTextureRole& outRole )
    {
        // 그래픽스 셰이더는 원본 번호를 루트 상수 g_SwDrawSource 로 읽는다(binding.hlsli 2 절). 계약 검사가 그 읽기도 SourceColor 로 세게 한다.
        static constexpr string_view kRootSourceName = "g_SwDrawSource";
        if ( variableName == kRootSourceName )
        {
            outRole = EngineTextureRole::SourceColor;
            return true;
        }
        static constexpr string_view kPrefix = "g_";
        static constexpr string_view kSuffix = "Index";
        const bool                   bShaped = variableName.size() > kPrefix.size() + kSuffix.size() && variableName.substr( 0, kPrefix.size() ) == kPrefix &&
                             variableName.substr( variableName.size() - kSuffix.size() ) == kSuffix;
        return bShaped && tryParseAttachmentRole( variableName.substr( kPrefix.size(), variableName.size() - kPrefix.size() - kSuffix.size() ), outRole );
    }

    EngineTextureRole resolveRenderPassInputRole( string_view attachmentName, bool bDepthFormat, string_view declaredRole )
    {
        EngineTextureRole declared{ EngineTextureRole::Invalid };
        if ( declaredRole.empty() == false && tryParseAttachmentRole( declaredRole, declared ) )
            return declared;
        for ( const FixedRoleName& fixed : s_arrFixedRoleName )
        {
            if ( attachmentName == fixed._pName )
                return fixed._role;
        }
        return bDepthFormat ? EngineTextureRole::SceneDepth : EngineTextureRole::SourceColor;
    }

    bool RenderPassInputSignature::hasRole( EngineTextureRole role ) const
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
