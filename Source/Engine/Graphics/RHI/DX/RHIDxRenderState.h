/**
 * @file RHIDxRenderState.h
 * @brief 렌더 상태 값(블렌드 · 비교 · 스텐실)을 D3D 값으로 옮깁니다(DX11, DX12 공유).
 * @details D3D11 과 D3D12 의 상태 열거는 이름 앞머리만 다르고 값이 같다 — 아래 `static_assert` 가 그것을 확인하고 변환은 한 벌로 둔다. `TDxEnum` 은 그 백엔드의 열거(`D3D11_BLEND` · `D3D12_BLEND` …)다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"

#include "Engine/Base/EnginePlatformHeaders.h"
#include "Engine/Graphics/RHI/RHIScissorRect.h"
#include "Engine/Graphics/RHI/RHIViewport.h"
#include "Engine/GraphicsCore/RenderState.h"

#if defined( SW_PLATFORM_WINDOWS )

namespace sw
{
    static_assert( static_cast<int32>( D3D11_BLEND_ZERO ) == D3D12_BLEND_ZERO && static_cast<int32>( D3D11_BLEND_ONE ) == D3D12_BLEND_ONE && static_cast<int32>( D3D11_BLEND_SRC_COLOR ) == D3D12_BLEND_SRC_COLOR &&
                       static_cast<int32>( D3D11_BLEND_INV_SRC_COLOR ) == D3D12_BLEND_INV_SRC_COLOR && static_cast<int32>( D3D11_BLEND_SRC_ALPHA ) == D3D12_BLEND_SRC_ALPHA &&
                       static_cast<int32>( D3D11_BLEND_INV_SRC_ALPHA ) == D3D12_BLEND_INV_SRC_ALPHA && static_cast<int32>( D3D11_BLEND_DEST_COLOR ) == D3D12_BLEND_DEST_COLOR &&
                       static_cast<int32>( D3D11_BLEND_INV_DEST_COLOR ) == D3D12_BLEND_INV_DEST_COLOR && static_cast<int32>( D3D11_BLEND_DEST_ALPHA ) == D3D12_BLEND_DEST_ALPHA &&
                       static_cast<int32>( D3D11_BLEND_INV_DEST_ALPHA ) == D3D12_BLEND_INV_DEST_ALPHA && static_cast<int32>( D3D11_BLEND_SRC_ALPHA_SAT ) == D3D12_BLEND_SRC_ALPHA_SAT,
                   "D3D11_BLEND and D3D12_BLEND must share values" );
    static_assert( static_cast<int32>( D3D11_BLEND_OP_ADD ) == D3D12_BLEND_OP_ADD && static_cast<int32>( D3D11_BLEND_OP_SUBTRACT ) == D3D12_BLEND_OP_SUBTRACT &&
                       static_cast<int32>( D3D11_BLEND_OP_REV_SUBTRACT ) == D3D12_BLEND_OP_REV_SUBTRACT && static_cast<int32>( D3D11_BLEND_OP_MIN ) == D3D12_BLEND_OP_MIN && static_cast<int32>( D3D11_BLEND_OP_MAX ) == D3D12_BLEND_OP_MAX,
                   "D3D11_BLEND_OP and D3D12_BLEND_OP must share values" );
    static_assert( static_cast<int32>( D3D11_COMPARISON_NEVER ) == D3D12_COMPARISON_FUNC_NEVER && static_cast<int32>( D3D11_COMPARISON_LESS ) == D3D12_COMPARISON_FUNC_LESS &&
                       static_cast<int32>( D3D11_COMPARISON_EQUAL ) == D3D12_COMPARISON_FUNC_EQUAL && static_cast<int32>( D3D11_COMPARISON_LESS_EQUAL ) == D3D12_COMPARISON_FUNC_LESS_EQUAL &&
                       static_cast<int32>( D3D11_COMPARISON_GREATER ) == D3D12_COMPARISON_FUNC_GREATER && static_cast<int32>( D3D11_COMPARISON_NOT_EQUAL ) == D3D12_COMPARISON_FUNC_NOT_EQUAL &&
                       static_cast<int32>( D3D11_COMPARISON_GREATER_EQUAL ) == D3D12_COMPARISON_FUNC_GREATER_EQUAL && static_cast<int32>( D3D11_COMPARISON_ALWAYS ) == D3D12_COMPARISON_FUNC_ALWAYS,
                   "D3D11_COMPARISON_FUNC and D3D12_COMPARISON_FUNC must share values" );
    static_assert( static_cast<int32>( D3D11_STENCIL_OP_KEEP ) == D3D12_STENCIL_OP_KEEP && static_cast<int32>( D3D11_STENCIL_OP_ZERO ) == D3D12_STENCIL_OP_ZERO && static_cast<int32>( D3D11_STENCIL_OP_REPLACE ) == D3D12_STENCIL_OP_REPLACE &&
                       static_cast<int32>( D3D11_STENCIL_OP_INCR_SAT ) == D3D12_STENCIL_OP_INCR_SAT && static_cast<int32>( D3D11_STENCIL_OP_DECR_SAT ) == D3D12_STENCIL_OP_DECR_SAT && static_cast<int32>( D3D11_STENCIL_OP_INVERT ) == D3D12_STENCIL_OP_INVERT &&
                       static_cast<int32>( D3D11_STENCIL_OP_INCR ) == D3D12_STENCIL_OP_INCR && static_cast<int32>( D3D11_STENCIL_OP_DECR ) == D3D12_STENCIL_OP_DECR,
                   "D3D11_STENCIL_OP and D3D12_STENCIL_OP must share values" );

    /** @brief 렌더 상태 값을 D3D 값으로 옮깁니다. 표는 D3D12 값이고(위 static_assert 로 D3D11 과 같다) 상태를 더하고 줄을 잊으면 `makeKeyedEnumTable` 이 컴파일을 멈춘다. */
    struct RHIDxRenderState
    {
        static constexpr auto kArrBlend     = makeKeyedEnumTable<BlendFactor, D3D12_BLEND>( {
            {               BlendFactor::Zero,           D3D12_BLEND_ZERO},
            {                BlendFactor::One,            D3D12_BLEND_ONE},
            {           BlendFactor::SrcColor,      D3D12_BLEND_SRC_COLOR},
            {     BlendFactor::InvSourceColor,  D3D12_BLEND_INV_SRC_COLOR},
            {           BlendFactor::SrcAlpha,      D3D12_BLEND_SRC_ALPHA},
            {     BlendFactor::InvSourceAlpha,  D3D12_BLEND_INV_SRC_ALPHA},
            {           BlendFactor::DstColor,     D3D12_BLEND_DEST_COLOR},
            {BlendFactor::InvDestinationColor, D3D12_BLEND_INV_DEST_COLOR},
            {           BlendFactor::DstAlpha,     D3D12_BLEND_DEST_ALPHA},
            {BlendFactor::InvDestinationAlpha, D3D12_BLEND_INV_DEST_ALPHA},
            {   BlendFactor::SrcAlphaSaturate,  D3D12_BLEND_SRC_ALPHA_SAT},
        } );
        static constexpr auto kArrBlendOp   = makeKeyedEnumTable<BlendOp, D3D12_BLEND_OP>( {
            {            BlendOp::Add,          D3D12_BLEND_OP_ADD},
            {       BlendOp::Subtract,     D3D12_BLEND_OP_SUBTRACT},
            {BlendOp::ReverseSubtract, D3D12_BLEND_OP_REV_SUBTRACT},
            {            BlendOp::Min,          D3D12_BLEND_OP_MIN},
            {            BlendOp::Max,          D3D12_BLEND_OP_MAX},
        } );
        static constexpr auto kArrCompare   = makeKeyedEnumTable<CompareOp, D3D12_COMPARISON_FUNC>( {
            {       CompareOp::Never,         D3D12_COMPARISON_FUNC_NEVER},
            {        CompareOp::Less,          D3D12_COMPARISON_FUNC_LESS},
            {       CompareOp::Equal,         D3D12_COMPARISON_FUNC_EQUAL},
            {   CompareOp::LessEqual,    D3D12_COMPARISON_FUNC_LESS_EQUAL},
            {     CompareOp::Greater,       D3D12_COMPARISON_FUNC_GREATER},
            {    CompareOp::NotEqual,     D3D12_COMPARISON_FUNC_NOT_EQUAL},
            {CompareOp::GreaterEqual, D3D12_COMPARISON_FUNC_GREATER_EQUAL},
            {      CompareOp::Always,        D3D12_COMPARISON_FUNC_ALWAYS},
        } );
        static constexpr auto kArrStencilOp = makeKeyedEnumTable<StencilOp, D3D12_STENCIL_OP>( {
            {          StencilOp::Keep,     D3D12_STENCIL_OP_KEEP},
            {          StencilOp::Zero,     D3D12_STENCIL_OP_ZERO},
            {       StencilOp::Replace,  D3D12_STENCIL_OP_REPLACE},
            {StencilOp::IncrementClamp, D3D12_STENCIL_OP_INCR_SAT},
            {StencilOp::DecrementClamp, D3D12_STENCIL_OP_DECR_SAT},
            {        StencilOp::Invert,   D3D12_STENCIL_OP_INVERT},
            { StencilOp::IncrementWrap,     D3D12_STENCIL_OP_INCR},
            { StencilOp::DecrementWrap,     D3D12_STENCIL_OP_DECR},
        } );

        template <typename TDxEnum>
        static TDxEnum toBlend( BlendFactor factor )
        {
            return static_cast<TDxEnum>( kArrBlend[factor] );
        }

        template <typename TDxEnum>
        static TDxEnum toBlendOp( BlendOp op )
        {
            return static_cast<TDxEnum>( kArrBlendOp[op] );
        }

        template <typename TDxEnum>
        static TDxEnum toCompare( CompareOp func )
        {
            return static_cast<TDxEnum>( kArrCompare[func] );
        }

        template <typename TDxEnum>
        static TDxEnum toStencilOp( StencilOp op )
        {
            return static_cast<TDxEnum>( kArrStencilOp[op] );
        }

        /** @brief 뷰포트를 `D3D11_VIEWPORT` · `D3D12_VIEWPORT` 로 옮깁니다(필드 이름이 같다). */
        template <typename TDxViewport>
        static TDxViewport toViewport( const RHIViewport& viewport )
        {
            TDxViewport dxViewport{};
            dxViewport.TopLeftX = viewport._x;
            dxViewport.TopLeftY = viewport._y;
            dxViewport.Width    = viewport._width;
            dxViewport.Height   = viewport._height;
            dxViewport.MinDepth = viewport._minDepth;
            dxViewport.MaxDepth = viewport._maxDepth;
            return dxViewport;
        }

        /** @brief 가위 사각형을 `RECT`(`D3D11_RECT` · `D3D12_RECT` 의 정의)로 옮깁니다. */
        static RECT toRect( const RHIScissorRect& rect )
        {
            return RECT{ static_cast<LONG>( rect._x ), static_cast<LONG>( rect._y ), static_cast<LONG>( rect._x + rect._width ), static_cast<LONG>( rect._y + rect._height ) };
        }
    };
} // namespace sw

#endif
