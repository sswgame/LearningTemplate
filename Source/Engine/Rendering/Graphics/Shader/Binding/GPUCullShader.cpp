#include "pch.h"

#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"

#include "Core/Registry/RegistrationList.h"

namespace sw
{
    // 엔진 컴퓨트 셰이더 형식의 이름 등록이다 — 패스 종류 표(`engine/render/pass_types/default.passtypes.xml`)의 `_computeShader` 가 이 이름으로 매개변수 표를 고른다.
    // 형식을 더하면 여기 한 줄을 더한다(표의 줄이 등록하지 않은 이름을 적으면 표 로드가 오류로 멈춘다).
    SW_COMPUTE_SHADER( GPUCullShader );
    SW_COMPUTE_SHADER( MeshletCullShader );
    SW_COMPUTE_SHADER( InstanceSortShader );
    SW_COMPUTE_SHADER( InstanceAnimationShader );
    SW_COMPUTE_SHADER( MeshMorphShader );
    SW_COMPUTE_SHADER( SkinPaletteShader );
    SW_COMPUTE_SHADER( MeshSkinShader );
    SW_COMPUTE_SHADER( StrandHairSimulateShader );
    SW_COMPUTE_SHADER( WaterRippleSimulateShader );
    SW_COMPUTE_SHADER( SurfaceDeformSimulateShader );
    SW_COMPUTE_SHADER( LightGridShader );
    SW_COMPUTE_SHADER( HZBBuildShader );
    SW_COMPUTE_SHADER( VFXSimulationShader );
    SW_COMPUTE_SHADER( VFXParticleSortShader );
    SW_COMPUTE_SHADER( VFXMeshInstanceShader );
    SW_COMPUTE_SHADER( SceneVoxelizeShader );
    SW_COMPUTE_SHADER( ProbeUpdateShader );
    SW_COMPUTE_SHADER( ReflectionFilterShader );
    SW_COMPUTE_SHADER( CanvasMarkerShader );
    SW_COMPUTE_SHADER( DeferredTileClassifyShader );
    SW_COMPUTE_SHADER( GPUNanCheckShader );
} // namespace sw
