/**
 * @file RHIDxRenderState.h
 * @brief 렌더 상태 값(블렌드 · 비교 · 스텐실)을 D3D 값으로 옮깁니다(DX11, DX12 공유).
 * @details D3D11 과 D3D12 의 상태 열거는 이름 앞머리만 다르고 값이 같다 — 아래 `static_assert` 가 그것을 확인하고 변환은 한 벌로 둔다. `TDxEnum` 은 그 백엔드의 열거(`D3D11_BLEND` · `D3D12_BLEND` …)다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"

#include "Engine/Base/EnginePlatformHeaders.h"
#include "Engine/Rendering/Graphics/Core/RHISurfaceExtent.h"
#include "Engine/Rendering/Graphics/Core/RenderState.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIViewport.h"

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
    static_assert( static_cast<int32>( D3D11_FILL_WIREFRAME ) == D3D12_FILL_MODE_WIREFRAME && static_cast<int32>( D3D11_FILL_SOLID ) == D3D12_FILL_MODE_SOLID &&
                       static_cast<int32>( D3D11_CULL_NONE ) == D3D12_CULL_MODE_NONE && static_cast<int32>( D3D11_CULL_FRONT ) == D3D12_CULL_MODE_FRONT &&
                       static_cast<int32>( D3D11_CULL_BACK ) == D3D12_CULL_MODE_BACK,
                   "D3D11 and D3D12 fill and cull modes must share values" );

    /** @brief 렌더 상태 값을 D3D 값으로 옮깁니다. 표는 D3D12 값이고(위 static_assert 로 D3D11 과 같다) 상태를 더하고 줄을 잊으면 `EnumArray::makeKeyed` 가 컴파일을 멈춘다. */
    struct RHIDxRenderState
    {
        static constexpr auto kArrBlend     = EnumArray<BlendFactor, D3D12_BLEND>::makeKeyed( {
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
        static constexpr auto kArrBlendOp   = EnumArray<BlendOp, D3D12_BLEND_OP>::makeKeyed( {
            {            BlendOp::Add,          D3D12_BLEND_OP_ADD},
            {       BlendOp::Subtract,     D3D12_BLEND_OP_SUBTRACT},
            {BlendOp::ReverseSubtract, D3D12_BLEND_OP_REV_SUBTRACT},
            {            BlendOp::Min,          D3D12_BLEND_OP_MIN},
            {            BlendOp::Max,          D3D12_BLEND_OP_MAX},
        } );
        static constexpr auto kArrCompare   = EnumArray<CompareOp, D3D12_COMPARISON_FUNC>::makeKeyed( {
            {       CompareOp::Never,         D3D12_COMPARISON_FUNC_NEVER},
            {        CompareOp::Less,          D3D12_COMPARISON_FUNC_LESS},
            {       CompareOp::Equal,         D3D12_COMPARISON_FUNC_EQUAL},
            {   CompareOp::LessEqual,    D3D12_COMPARISON_FUNC_LESS_EQUAL},
            {     CompareOp::Greater,       D3D12_COMPARISON_FUNC_GREATER},
            {    CompareOp::NotEqual,     D3D12_COMPARISON_FUNC_NOT_EQUAL},
            {CompareOp::GreaterEqual, D3D12_COMPARISON_FUNC_GREATER_EQUAL},
            {      CompareOp::Always,        D3D12_COMPARISON_FUNC_ALWAYS},
        } );
        static constexpr auto kArrStencilOp = EnumArray<StencilOp, D3D12_STENCIL_OP>::makeKeyed( {
            {          StencilOp::Keep,     D3D12_STENCIL_OP_KEEP},
            {          StencilOp::Zero,     D3D12_STENCIL_OP_ZERO},
            {       StencilOp::Replace,  D3D12_STENCIL_OP_REPLACE},
            {StencilOp::IncrementClamp, D3D12_STENCIL_OP_INCR_SAT},
            {StencilOp::DecrementClamp, D3D12_STENCIL_OP_DECR_SAT},
            {        StencilOp::Invert,   D3D12_STENCIL_OP_INVERT},
            { StencilOp::IncrementWrap,     D3D12_STENCIL_OP_INCR},
            { StencilOp::DecrementWrap,     D3D12_STENCIL_OP_DECR},
        } );
        static constexpr auto kArrCullMode  = EnumArray<CullMode, D3D12_CULL_MODE>::makeKeyed( {
            { CullMode::None,  D3D12_CULL_MODE_NONE},
            {CullMode::Front, D3D12_CULL_MODE_FRONT},
            { CullMode::Back,  D3D12_CULL_MODE_BACK},
        } );

        /** @brief 래스터 칸(채우기 · 컬 · 앞면 · 깊이 자르기 · 바이어스)을 `D3D11_RASTERIZER_DESC` · `D3D12_RASTERIZER_DESC` 에 옮깁니다(필드 이름 · 값이 같다). 가위 · 다중 표본 칸은 부르는 쪽 몫이다. */
        template <typename TDxRasterizer>
        static void fillRasterizer( const RenderState& state, TDxRasterizer& outValue )
        {
            const D3D12_FILL_MODE fillMode = state._fillMode == FillMode::Wireframe ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
            outValue.FillMode              = static_cast<decltype( outValue.FillMode )>( fillMode );
            outValue.CullMode              = static_cast<decltype( outValue.CullMode )>( kArrCullMode[state._cullMode] );
            outValue.FrontCounterClockwise = state._frontFace == FrontFace::CounterClockwise ? TRUE : FALSE;
            // 기본은 가까운 · 먼 평면에서 자른다(Vulkan depthClampEnable 끔 · GL GL_DEPTH_CLAMP 끔과 같다). D3D12 서술의 0 기본값은 자르지 않는다.
            outValue.DepthClipEnable      = state._bEnableDepthClip != SW_FALSE ? TRUE : FALSE;
            outValue.DepthBias            = state._depthBias; // 다른 백엔드와 같은 상수 · 기울기 두 칸(FixedRenderState::_depthBias)
            outValue.SlopeScaledDepthBias = state._slopeScaledDepthBias;
        }

        /** @brief 깊이 · 스텐실 칸을 `D3D11_DEPTH_STENCIL_DESC` · `D3D12_DEPTH_STENCIL_DESC` 에 옮깁니다. 스텐실 참조 값은 PSO 밖의 상태라 부르는 쪽이 레코드에 둔다. */
        template <typename TDxDepthStencil>
        static void fillDepthStencil( const RenderState& state, TDxDepthStencil& outValue )
        {
            using TCompare            = decltype( outValue.DepthFunc );
            using TStencilOp          = decltype( outValue.FrontFace.StencilFailOp );
            using TWriteMask          = decltype( outValue.DepthWriteMask );
            outValue.DepthEnable      = state._bEnableDepthTest != SW_FALSE ? TRUE : FALSE;
            outValue.DepthWriteMask   = static_cast<TWriteMask>( state._bEnableDepthWrite != SW_FALSE ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO );
            outValue.DepthFunc        = toCompare<TCompare>( state._depthCompare );
            outValue.StencilEnable    = state._bEnableStencil != SW_FALSE ? TRUE : FALSE;
            outValue.StencilReadMask  = state._stencilReadMask;
            outValue.StencilWriteMask = state._stencilWriteMask;
            outValue.FrontFace        = { toStencilOp<TStencilOp>( state._stencilFrontFail ), toStencilOp<TStencilOp>( state._stencilFrontDepthFail ),
                                          toStencilOp<TStencilOp>( state._stencilFrontPass ), toCompare<TCompare>( state._stencilFrontCompare ) };
            outValue.BackFace         = { toStencilOp<TStencilOp>( state._stencilBackFail ), toStencilOp<TStencilOp>( state._stencilBackDepthFail ),
                                          toStencilOp<TStencilOp>( state._stencilBackPass ), toCompare<TCompare>( state._stencilBackCompare ) };
        }

        /**
         * @brief 렌더 타깃 하나의 블렌드 칸을 `D3D11_RENDER_TARGET_BLEND_DESC` · `D3D12_RENDER_TARGET_BLEND_DESC` 에 옮깁니다(쓰기 마스크 비트도 같다, ColorWriteMask).
         * @details 쓰지 않는 칸도 기본 상태(`BlendTargetState{}`)로 채운다. 0 은 D3D 블렌드 계수 값이 아니다.
         */
        template <typename TDxBlendTarget>
        static void fillBlendTarget( const BlendTargetState& source, TDxBlendTarget& outValue )
        {
            using TBlend                   = decltype( outValue.SrcBlend );
            using TBlendOp                 = decltype( outValue.BlendOp );
            outValue.RenderTargetWriteMask = static_cast<UINT8>( source._colorWriteMask );
            outValue.BlendEnable           = source._bEnableBlend != SW_FALSE ? TRUE : FALSE;
            outValue.SrcBlend              = toBlend<TBlend>( source._sourceColor );
            outValue.DestBlend             = toBlend<TBlend>( source._destinationColor );
            outValue.BlendOp               = toBlendOp<TBlendOp>( source._colorOp );
            outValue.SrcBlendAlpha         = toBlend<TBlend>( source._sourceAlpha );
            outValue.DestBlendAlpha        = toBlend<TBlend>( source._destinationAlpha );
            outValue.BlendOpAlpha          = toBlendOp<TBlendOp>( source._alphaOp );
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

    private:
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
    };
} // namespace sw

#endif
