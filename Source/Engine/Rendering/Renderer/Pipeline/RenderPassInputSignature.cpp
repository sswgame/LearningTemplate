#include "pch.h"

#include "Engine/Rendering/Renderer/Pipeline/RenderPassInputSignature.h"

#include "Core/Container/EnumArray.h"

#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /// 칸 역할마다 파이프라인 첨부가 맡을 수 있는지입니다. 줄마다 열거자를 적어(EnumArray::makeKeyed) 새 칸을 더하면 여기서 정하게 한다.
        /// false 인 칸은 프레임이 스스로 건다(쿠키 아틀라스 · 노출 · 그레이딩 LUT · 먼지 마스크 · 표면 변형 · 비 가림 · 물 잔물결 · 가상 그림자 풀).
        constexpr auto s_arrAttachmentRole = EnumArray<EngineTextureRole, bool>::makeKeyed( {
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
            {         EngineTextureRole::WaterRipple, false},
            {        EngineTextureRole::ShadowMoment,  true},
            {   EngineTextureRole::VirtualShadowPool, false},
        } );
    } // namespace

    const utf8* RenderPassInputSignature::getEngineTextureRoleName( EngineTextureRole role )
    {
        return role < EngineTextureRole::Count ? EnumNameCache::getEnumName( role ) : "Invalid";
    }

    bool RenderPassInputSignature::tryParseAttachmentRole( string_view roleName, EngineTextureRole& outRole )
    {
        return EnumRange<EngineTextureRole>::tryGetEnumIf( [roleName]( EngineTextureRole role )
        { return s_arrAttachmentRole[role] && roleName == EnumNameCache::getEnumName( role ); }, outRole );
    }

    bool RenderPassInputSignature::isAttachmentRole( EngineTextureRole role )
    {
        return role < EngineTextureRole::Count && s_arrAttachmentRole[role];
    }

    bool RenderPassInputSignature::tryParseRoleIndexVariable( string_view variableName, EngineTextureRole& outRole )
    {
        // 그래픽스 셰이더는 원본 번호를 루트 상수 g_SwDrawSource 로 읽는다(binding.hlsli 2 절). 계약 검사가 그 읽기도 SourceColor 로 세게 한다.
        static constexpr string_view kRootSourceName = "g_SwDrawSource";
        if ( variableName == kRootSourceName )
        {
            outRole = EngineTextureRole::SourceColor;
            return true;
        }
        shaderslot::BindlessIndexField field{};
        const bool                     bTextureField = shaderslot::BindlessIndexField::tryParse( variableName, field ) && field._source == shaderslot::BindlessIndexField::Source::EngineTexture;
        if ( bTextureField == false )
            return false;
        const EngineTextureRole role = static_cast<EngineTextureRole>( field._ordinal );
        if ( s_arrAttachmentRole[role] == false )
            return false;
        outRole = role;
        return true;
    }

    bool RenderPassInputSignature::hasRole( EngineTextureRole role ) const
    {
        const EngineTextureRole* const pOptionalEnd = _arrOptional + _optionalCount;
        return isRequired( role ) || std::find( _arrOptional, pOptionalEnd, role ) != pOptionalEnd;
    }

    bool RenderPassInputSignature::isRequired( EngineTextureRole role ) const
    {
        const EngineTextureRole* const pRequiredEnd = _arrRequired + _requiredCount;
        return std::find( _arrRequired, pRequiredEnd, role ) != pRequiredEnd;
    }

    const RenderPassInputSignature* RenderPassInputSignature::find( const hashed_string& type )
    {
        const RenderPassTypeInfo& info = RenderPassTypeInfo::find( type );
        return info.hasInputContract() ? &info.getInputContract() : nullptr;
    }
} // namespace sw
