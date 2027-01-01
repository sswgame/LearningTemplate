/**
 * @file SurfaceDeformWatches.cpp
 * @brief 표면 변형 층의 칸(깊이 · 젖음 · 수면 물결)을 읽는 자동화 감시 값입니다. 칸은 GPU 에만 있어 셰이더가 샘플하는 텍스처를 되읽는다(`SurfaceDeformReadback`).
 * @details 되읽기는 몇 프레임 늦어 물은 프레임에는 값이 없다. 시나리오는 `<Expect>` 가 아니라 `<WaitUntil>` 로 읽는다. 값은 물은 때까지 넣은 자국이 다 풀린 프레임의 것이다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Client/Render/RenderDebugRegistrySubsystem.h"
#include "Dev/Tools/Client/Render/RenderTargetReadback.h"
#include "Dev/Tools/Client/Render/SurfaceDeformReadback.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/World/Environment/Surface/SurfaceDeformLayer.h"
#include "Engine/World/Environment/Surface/SurfaceDeformSubsystem.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "shared/surface/surface_deform_params.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kSurfaceDeformWatchField{};
        template <>
        constexpr PrivateField<&SurfaceDeformSubsystem::_pLayer> kSurfaceDeformWatchField<struct DeformLayer>{};
        template <>
        constexpr PrivateField<&SurfaceDeformLayer::_next> kSurfaceDeformWatchField<struct NextFrame>{};

        struct SurfaceDeformWatchesInternal
        {
            /// @brief 8 비트 채널의 반 단계입니다. 이보다 가까우면 같은 값으로 저장된다.
            static constexpr float32 kHalfStep = 0.5f / 255.0f;

            /** @brief 창의 칸 구간입니다(끝은 넣지 않는다). */
            struct CellRect
            {
                uint32 _minX{ 0 };
                uint32 _minZ{ 0 };
                uint32 _endX{ 0 };
                uint32 _endZ{ 0 };
            };

            /** @brief 사본의 창에서 월드 (@p minX .. @p maxX, @p minZ .. @p maxZ) 에 걸친 칸입니다. 창 밖은 자른다. */
            static CellRect findCells( const SurfaceDeformSnapshot& snapshot, float32 minX, float32 minZ, float32 maxX, float32 maxZ )
            {
                const uint32  resolution   = snapshot._layout._width;
                const float32 cellsPerUnit = snapshot._params._z * static_cast<float32>( resolution );
                const auto    toCell       = [&]( float32 world, float32 windowMin, float32 offset )
                { return MathUtil::floorToIntClamped( ( world - windowMin ) * cellsPerUnit + offset, 0u, resolution ); };
                return CellRect{ toCell( minX, snapshot._params._x, 0.0f ), toCell( minZ, snapshot._params._y, 0.0f ), toCell( maxX, snapshot._params._x, 1.0f ),
                                 toCell( maxZ, snapshot._params._y, 1.0f ) };
            }

            /** @brief @p rect 의 칸마다 텍셀 값(0..1 네 채널)으로 @p visit 을 부릅니다. */
            template <typename TVisit>
            static void forEachTexel( const SurfaceDeformSnapshot& snapshot, const CellRect& rect, const TVisit& visit )
            {
                const RenderTargetReadback::TexelReader reader = RenderTargetReadback::makeTexelReader( snapshot._listByte, snapshot._layout, RHIFormat::R8G8B8A8_UNORM, false );
                for ( uint32 z = rect._minZ; z < rect._endZ; ++z )
                {
                    for ( uint32 x = rect._minX; x < rect._endX; ++x )
                    {
                        float4 texel{};
                        if ( reader.read( x, z, texel ) )
                            visit( texel );
                    }
                }
            }

            /**
             * @brief 감시 값 하나의 본문입니다 — 씬의 층을 찾아 사본을 @p compute 에 넘기고 그 수를 적습니다. 층이 없으면(찍은 적 없음) 0 입니다.
             * @return 씬이 없거나 사본이 아직 오지 않았으면 까닭을 적고 false 입니다.
             */
            template <typename TCompute>
            [[nodiscard]] static bool tryCompute( const AutomationWatchQuery& query, AutomationWatchValue& outValue, const TCompute& compute )
            {
                const SurfaceDeformSubsystem* const pSystem   = query.findSceneSubsystem<SurfaceDeformSubsystem>();
                RenderDebugRegistrySubsystem* const pRegistry = engine::EngineScopeUtil::findSubsystem<RenderDebugRegistrySubsystem>();
                if ( pSystem == nullptr || pRegistry == nullptr )
                    return false;
                const shared_ptr<SurfaceDeformLayer>& pLayer = kSurfaceDeformWatchField<DeformLayer>.read( *pSystem );
                if ( pLayer == nullptr )
                {
                    outValue.setNumber( 0u );
                    return true;
                }
                const shared_ptr<const SurfaceDeformSnapshot> pSnapshot = pRegistry->getSurfaceDeformRequest().findOrRequest( pLayer );
                if ( pSnapshot == nullptr )
                {
                    outValue.setText( "reading the deform texture back - wait with <WaitUntil>" );
                    return false;
                }
                outValue.setNumber( compute( *pSnapshot ) );
                return true;
            }

            /** @brief 텍셀 @p texel 이 꺼진 깊이(m, 솟았으면 음수)입니다(surface_deform_layer.hlsli 의 인코딩). */
            static float32 computeDepth( const float4& texel, float32 depthRange ) { return ( texel._y - texel._x ) * depthRange; }

            /** @brief 감시 값 `Surface.DeformDepth` 입니다. 키 "x z"(월드 m) 자리가 꺼진 깊이(m, 솟았으면 음수)입니다. */
            [[nodiscard]] static bool tryGetDepth( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                float32 arrPoint[2]{};
                if ( StringUtil::parseExactFloats( query._key, " ", arrPoint, 2 ) == false )
                {
                    outValue.setText( "key must be 'x z' (world meters)" );
                    return false;
                }
                return tryCompute( query, outValue, [&arrPoint]( const SurfaceDeformSnapshot& snapshot )
                {
                    float32 depth = 0.0f; // 창 밖은 찍은 적이 없는 땅이다
                    forEachTexel( snapshot, findCells( snapshot, arrPoint[0], arrPoint[1], arrPoint[0], arrPoint[1] ), [&]( const float4& texel )
                    { depth = computeDepth( texel, snapshot._params._w ); } );
                    return depth;
                } );
            }

            /** @brief 감시 값 `Surface.DeformDeepestNear` 입니다. 키 "x z r"(월드 m) — (x, z) 둘레 한 변 2r 정사각형 안에서 가장 깊이 꺼진 깊이(m)입니다. */
            [[nodiscard]] static bool tryGetDeepestNear( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                float32 arrArea[3]{};
                if ( StringUtil::parseExactFloats( query._key, " ", arrArea, 3 ) == false || arrArea[2] < 0.0f )
                {
                    outValue.setText( "key must be 'x z r' (world meters, r >= 0)" );
                    return false;
                }
                return tryCompute( query, outValue, [&arrArea]( const SurfaceDeformSnapshot& snapshot )
                {
                    const float32  halfSize = arrArea[2];
                    const CellRect rect     = findCells( snapshot, arrArea[0] - halfSize, arrArea[1] - halfSize, arrArea[0] + halfSize, arrArea[1] + halfSize );
                    float32        deepest  = 0.0f;
                    forEachTexel( snapshot, rect, [&]( const float4& texel )
                    { deepest = MathUtil::max( deepest, computeDepth( texel, snapshot._params._w ) ); } );
                    return deepest;
                } );
            }

            /** @brief 창 전체에서 채널 @p kChannel 이 @p restValue 와 다른 칸의 수입니다. */
            template <float32 float4::* kChannel>
            static uint32 countChanged( const SurfaceDeformSnapshot& snapshot, float32 restValue )
            {
                uint32 count = 0;
                forEachTexel( snapshot, CellRect{ 0, 0, snapshot._layout._width, snapshot._layout._height }, [&count, restValue]( const float4& texel )
                { count += MathUtil::abs( texel.*kChannel - restValue ) > kHalfStep ? 1u : 0u; } );
                return count;
            }

            /** @brief 감시 값 `Surface.DeformWetTexels` 입니다. 젖은 자국이 아직 마르지 않은 칸 수입니다. */
            [[nodiscard]] static bool tryGetWetTexels( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return tryCompute( query, outValue, []( const SurfaceDeformSnapshot& snapshot )
                { return countChanged<&float4::_z>( snapshot, shadermath::SurfaceDeformPacking::encodeWetness( 0.0f ) ); } );
            }

            /**
             * @brief 감시 값 `Surface.RippleActive` 입니다. 물결이 아직 일면 1, 잔잔하면 0 입니다.
             * @details 층이 CPU 에서 셈한 잦아드는 틱을 읽어 바로 답한다. 되읽기(`RippleTexels`)는 늦게 와서 그동안 게임 시간이 흐르므로, 잦아들기를 기다리는 대기는 이 값을 쓴다.
             */
            [[nodiscard]] static bool tryGetRippleActive( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const SurfaceDeformSubsystem* const pSystem = query.findSceneSubsystem<SurfaceDeformSubsystem>();
                if ( pSystem == nullptr )
                    return false;
                const shared_ptr<SurfaceDeformLayer>& pLayer = kSurfaceDeformWatchField<DeformLayer>.read( *pSystem );
                outValue.setNumber( pLayer != nullptr && kSurfaceDeformWatchField<NextFrame>.read( *pLayer ).isRippleActive() ? 1u : 0u );
                return true;
            }

            /** @brief 감시 값 `Surface.RippleTexels` 입니다. 수면의 물결이 아직 잦아들지 않은 칸 수입니다(0 이면 잔잔한 수면). */
            [[nodiscard]] static bool tryGetRippleTexels( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return tryCompute( query, outValue, []( const SurfaceDeformSnapshot& snapshot )
                { return countChanged<&float4::_w>( snapshot, shadermath::SurfaceDeformPacking::encodeRipple( 0.0f, snapshot._params._w ) ); } );
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( surfaceDeformDepth, "Surface.DeformDepth", "Depth (m) the surface deform layer sank at key 'x z' (negative: raised; read back a few frames late)",
                               &SurfaceDeformWatchesInternal::tryGetDepth, false, true, Render );
    SW_AUTOMATION_QUERY_WATCH( surfaceDeformDeepestNear, "Surface.DeformDeepestNear", "Deepest sink (m) within the square of half side r around key 'x z r' (read back a few frames late)",
                               &SurfaceDeformWatchesInternal::tryGetDeepestNear, false, true, Render );
    SW_AUTOMATION_QUERY_WATCH( surfaceDeformWetTexels, "Surface.DeformWetTexels", "Texels of the surface deform layer still wet from wet footprints (read back a few frames late)",
                               &SurfaceDeformWatchesInternal::tryGetWetTexels, false, false, Render );
    SW_AUTOMATION_QUERY_WATCH( surfaceRippleTexels, "Surface.RippleTexels", "Texels of the surface deform layer whose water ripples have not died down yet (0: calm water; read back a few frames late)",
                               &SurfaceDeformWatchesInternal::tryGetRippleTexels, false, false, Render );
    SW_AUTOMATION_QUERY_WATCH( surfaceRippleActive, "Surface.RippleActive", "Whether water ripples on the surface deform layer are still moving (0: calm water; answered at once)",
                               &SurfaceDeformWatchesInternal::tryGetRippleActive, false, false, Simulation );
} // namespace sw
