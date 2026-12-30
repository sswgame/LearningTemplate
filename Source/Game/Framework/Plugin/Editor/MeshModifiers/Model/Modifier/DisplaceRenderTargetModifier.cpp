/**
 * @file DisplaceRenderTargetModifier.cpp
 * @brief 텍스처를 정점 UV 에서 표본해 그 높이만큼 법선 방향으로 옮기는 모디파이어입니다(렌더 타깃 변위의 베이크판).
 * @details 이름은 실시간 렌더 타깃 변위에서 왔지만, 에디터 베이크에는 매 프레임 그려지는 렌더 타깃이 없다 — 그래서 정적 텍스처 파일(`Texture`)로 대체한다.
 *          텍스처는 외부 입력 창구 `IMeshModifierInputs::loadTexture` 로 적용마다 한 번 얻어 읽는다. 높이 = 고른 채널(R · G · B · A · 밝기) - `Mid Level`,
 *          이동 = 법선 × `Amount` × 높이. UV 는 `Tiling` · `Offset` 으로 옮긴 뒤 표본한다.
 *          경로가 비었거나 양이 0 이거나 입력이 없거나 표본이 실패하면 항등이다. 웹캠 변위(`displacewebcam`)는 U 를 뒤집은 시작 값만 다른 같은 형식이다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Base/Asset/Texture/TextureImporter.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierTextureSampler.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    namespace
    {
        struct DisplaceRenderTargetModifierInternal
        {
            /** @brief 텍스처 칸이 받을 확장자 글입니다(산출물 DDS + `textures` 임포트 원본). */
            static string makeTextureAssetFilter()
            {
                string filter{ TextureImporter::kImportedExtension };
                ISubsystemLocator::getSubsystemFrom<EngineDefaultAssetsSubsystem>( editor::EditorSubsystem::findHostSubsystems() ).getIdentityRules().forEachSourceExtension( TextureImporter::kImportFolder, [&filter]( string_view extension )
                {
                    filter += ',';
                    filter += extension;
                } );
                return filter;
            }
        };
    } // namespace

    /** @brief 정적 텍스처로 대체한 렌더 타깃 변위입니다. */
    class DisplaceRenderTargetModifier final : public MeshModifier
    {
    public:
        static constexpr float32 kDefaultChannel = 4.0f; ///< 높이로 읽는 채널의 기본값 — 4 는 밝기

        DisplaceRenderTargetModifier()
            : MeshModifier()
            , _textureParam{
                  addParam( MeshModifierParamDef{ "Texture", MeshModifierParamType::AssetPath, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f }, 1, "Static texture used in place of the runtime render target" }
                                .withLayout( "Texture", "Static texture that replaces the realtime render target for editor baking" )
                                .withAssetFilter( DisplaceRenderTargetModifierInternal::makeTextureAssetFilter() ) )
        },
            _amountParam{ addParam( MeshModifierParamDef{ "Amount", MeshModifierParamType::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Displace", "Distance moved along the normal per unit height", "m" ) ) },
            _midLevelParam{ addParam( MeshModifierParamDef{ "Mid Level", MeshModifierParamType::Float, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Displace", "Texture value that causes no displacement" ) ) },
            _channelParam{ addParam( MeshModifierParamDef{ "Channel", MeshModifierParamType::Int, kTextureChannelRange, float3{ kDefaultChannel, 0.0f, 0.0f }, 1, "0 R 1 G 2 B 3 A 4 luminance" }.withLayout( "Displace", "Texture channel used as height (0 R, 1 G, 2 B, 3 A, 4 luminance)" ) ) },
            _tilingParam{ addParam( MeshModifierParamDef{ "Tiling", MeshModifierParamType::Vector3, kSignedAmountRange, float3{ 1.0f, 1.0f, 0.0f }, 1, "u v (z unused)" }.withLayout( "Mapping", "UV repeat count (z unused)" ) ) },
            _offsetParam{ addParam( MeshModifierParamDef{ "Offset", MeshModifierParamType::Vector3, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f }, 1, "u v (z unused)" }.withLayout( "Mapping", "UV offset (z unused)" ) ) }
        {
        }

        const utf8* getDescription() const override
        {
            return "Displaces vertices along the normal by a texture channel. The realtime render target is replaced by a static texture for editor baking.";
        }

        /**
         * @brief 웹캠 변위 프리셋입니다. 웹캠은 실행 환경 전용 입력이라 정적 텍스처가 프레임을 대신하고, 웹캠 영상은 보통 좌우가 뒤집혀 있어 U 를 뒤집어 둔다
         *        (Tiling (-1, 1) · Offset (1, 0) = u 를 1 - u 로).
         */
        static unique_ptr<MeshModifier> createWebCamPreset()
        {
            unique_ptr<DisplaceRenderTargetModifier> pModifier = make_unique<DisplaceRenderTargetModifier>();
            pModifier->setVector3( pModifier->_tilingParam, float3{ -1.0f, 1.0f, 0.0f } );
            pModifier->setVector3( pModifier->_offsetParam, float3{ 1.0f, 0.0f, 0.0f } );
            return pModifier;
        }

        bool needsGPUVertexUV() const override { return true; }

        /** @brief 텍스처 한 채널을 격자로 눌러 싣는다(`MeshModifier::packGPUTextureGrid`) - 타일링 · 오프셋 · 좌우 뒤집기는 셰이더가 UV 에 건다. */
        bool packGPUInputs( const MeshModifierContext& context, vector<float4>& outListValue ) const override
        {
            (void)MeshModifier::packGPUTextureGrid( context, getText( _textureParam ), getInt( _channelParam ), outListValue );
            return true;
        }

        /** @brief 텍스처를 적용 한 번에 한 번만 얻어 문맥에 싣고 정점 반복을 넘긴다 - 정점마다(법선 야코비안까지 셋씩) 캐시 잠금을 거치지 않는다. */
        void applyToMesh( MeshModifierMesh& inoutMesh, const MeshModifierContext& context ) const override
        {
            const IMeshModifierInputs* pInputs = context.getInputs();
            if ( pInputs == nullptr )
            {
                MeshModifier::applyToMesh( inoutMesh, context ); // 입력이 없으면 항등이다(deformPoint 가 텍스처 없음으로 거른다)
                return;
            }
            MeshModifierContext textured = context;
            textured._pTexture           = pInputs->loadTexture( getText( _textureParam ) );
            MeshModifier::applyToMesh( inoutMesh, textured );
        }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const float32 amount          = getFloat( _amountParam );
            const bool    bSampled        = context._pTexture != nullptr;
            const bool    bNoDisplacement = MathUtil::abs( amount ) < MathUtil::kEpsilon || bSampled == false;
            if ( bNoDisplacement )
                return point._position;
            const float3& tiling = getVector3( _tilingParam );
            const float3& offset = getVector3( _offsetParam );
            const float2  uv{ point._uv._x * tiling._x + offset._x, point._uv._y * tiling._y + offset._y };
            const float4  color = context._pTexture->sample( uv );
            return MeshModifier::fromFreePoint( shadermath::MeshModifierMath::applyTextureDisplace( MeshModifier::toFreePoint( point._position ), MeshModifier::toFreePoint( point._normal ),
                                                                                                    amount, MeshModifier::pickTextureChannel( color, getInt( _channelParam ) ),
                                                                                                    getFloat( _midLevelParam ), bSampled ) );
        }

    private:
        uint32 _textureParam;
        uint32 _amountParam;
        uint32 _midLevelParam;
        uint32 _channelParam;
        uint32 _tilingParam;
        uint32 _offsetParam;
    };

    SW_GAME_MESH_MODIFIER( DisplaceRenderTargetModifier, "displacerendertarget", "Displace Render Target (static texture)", "Data", SW_MODIFIER_DISPLACE_RENDER_TARGET );
    const MeshModifierRegistration s_displaceWebCamRegistration{ "displacewebcam", "Displace Web Cam (static frame - webcam is runtime only)", "Data", &DisplaceRenderTargetModifier::createWebCamPreset, SW_MODIFIER_DISPLACE_WEB_CAM };
} // namespace sw::editor
