/**
 * @file RenderPassNames.h
 * @brief 첨부 이름과 패스 상수 · 자원 이름의 hashed_string 캐시입니다(프레임 렌더러의 번역 단위들이 함께 쓴다).
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    /**
     * @struct AttachmentNames
     * @brief 어태치먼트와 패스 리소스 이름의 hashed_string 캐시입니다.
     * @details PassConstantNames 와 같은 이유로 둔다. hashed_string 생성은 전역 레지스트리 intern
     *          (FNV 해시, 32-way 샤드 뮤텍스, 조회)이다. 이 이름들은 모두 코드 리터럴이라
     *          값이 고정이므로 한 번만 intern 한다. 특히 `bindEngineTextures` 는 DX11 과 GL 경로에서
     *          드로우 호출마다 불리므로 이름을 그 자리에서 만들면 안 된다.
     * @note 문자열이 필요한 곳에는 `view()` 를 씁니다. 락 없는 O(1) 포인터 역참조입니다.
     */
    struct AttachmentNames
    {
        /// 첨부 이름 리터럴입니다(파이프라인 XML 의 첨부 `_name`).
        static constexpr const utf8* kSwapchain         = "Swapchain";
        static constexpr const utf8* kSceneColor        = "SceneColor";
        static constexpr const utf8* kSceneDepth        = "SceneDepth";
        static constexpr const utf8* kShadowMap         = "ShadowMap";
        static constexpr const utf8* kLocalShadowMap    = "LocalShadowMap";
        static constexpr const utf8* kGBufferAlbedo     = "GBufferAlbedo";
        static constexpr const utf8* kGBufferNormal     = "GBufferNormal";
        static constexpr const utf8* kGBufferMaterial   = "GBufferMaterial";
        static constexpr const utf8* kGBufferCustomData = "GBufferCustomData";

        hashed_string _swapchain{ AttachmentNames::kSwapchain };
        hashed_string _sceneColor{ AttachmentNames::kSceneColor };
        hashed_string _sceneDepth{ AttachmentNames::kSceneDepth };
        hashed_string _shadowMap{ AttachmentNames::kShadowMap };
        /// 점광 · 스폿 그림자 아틀라스 — 첨부 이름이 곧 역할 이름(`g_LocalShadowMapIndex`)이다. 그림자 캐시 층도 복원 드로우 동안 이 이름으로 건다.
        hashed_string _localShadowMap{ AttachmentNames::kLocalShadowMap };
        hashed_string _gbufferAlbedo{ AttachmentNames::kGBufferAlbedo };
        hashed_string _gbufferNormal{ AttachmentNames::kGBufferNormal };
        hashed_string _gbufferMaterial{ AttachmentNames::kGBufferMaterial };
        hashed_string _gbufferCustomData{ AttachmentNames::kGBufferCustomData };

        /**
         * @brief 엔진 텍스처 역할마다 셰이더가 보는 이름입니다(registerPassTexture 의 canonical 인자, 셰이더의 `g_<Role>Index`). 첨부 이름과 다를 수 있다.
         * @details 이름 표는 `shaderslot::emulated::kEngineTextureNames` 하나다. 역할마다 필드를 두면 표와 어긋날 수 있어 표를 한 번 intern 해 역할로만 꺼낸다.
         */
        EnumArray<EngineTextureRole, hashed_string> _arrEngineTexture{ makeEngineTextureNames() };

        /** @brief 역할의 셰이더 이름입니다. */
        const hashed_string& getEngineTexture( EngineTextureRole role ) const { return _arrEngineTexture[role]; }

    private:
        static EnumArray<EngineTextureRole, hashed_string> makeEngineTextureNames()
        {
            EnumArray<EngineTextureRole, hashed_string> arrName{};
            for ( const EngineTextureRole role : EnumRange<EngineTextureRole>{} )
                arrName[role] = hashed_string( shaderslot::emulated::kEngineTextureNames[role] );
            return arrName;
        }
    };

    /**
     * @brief 프로세스 전역 AttachmentNames 를 반환합니다.
     * @details 함수 지역 static 이라 문자열 레지스트리보다 먼저 초기화될 위험이 없다.
     */
    inline const AttachmentNames& attachmentNames()
    {
        static const AttachmentNames s_names{};
        return s_names;
    }

    /**
     * @brief PassCB 필드 · 패스 자원 이름의 hashed_string 캐시입니다.
     * @details hashed_string 생성은 전역 문자열 레지스트리에 intern 하는 작업이다(FNV 해시, 샤드 공유락, 조회). 리터럴은 값이 고정이므로
     *          (`g_World` 처럼 드로우마다 쓰는 것도) 한 번만 만들어 다시 쓴다. PassCB 필드는 `shaderslot::kPassConstantNames` 를 한 번 intern 한 표에서
     *          열거자로만 꺼낸다(필드마다 멤버를 두면 셰이더 표와 어긋날 수 있다).
     */
    struct PassConstantNames
    {
        EnumArray<PassConstant, hashed_string> _arrConstant{ makeConstantNames() };

        /// 패스 자원(구조 버퍼) 등록 키입니다. 셰이더의 `g_<이름>` 선언과 PassCB `g_<이름>Index` 에 대응한다(바인더가 `g_<이름>Index` 를 이 키로 채운다).
        hashed_string _swDecals{ "SwDecals" };                   ///< 데칼(decal.hlsl g_SwDecals, `FrameRenderState::_decalBuffer`)
        hashed_string _swLocalFogVolumes{ "SwLocalFogVolumes" }; ///< 지역 안개 볼륨(volumetric_fog.hlsl g_SwLocalFogVolumes, `FrameRenderState::_localFogVolumeBuffer`)
        hashed_string _swShadowTiles{ "SwShadowTiles" };         ///< 그림자 타일 표(binding.hlsli g_SwShadowTiles t11, `FrameShadowData::collectLocalTileViews`)
        hashed_string _swInstances{ "SwInstances" };
        hashed_string _swMorphVertices{ "SwMorphVertices" };           ///< GPU 가 변형한 정점 풀(g_SwMorphVertices t7)
        hashed_string _swSkinResultOffsets{ "SwSkinResultOffsets" };   ///< 스킨 칸 → 결과 시작 표(g_SwSkinResultOffsets t14)
        hashed_string _swPrevInstanceWorlds{ "SwPrevInstanceWorlds" }; ///< 인스턴스마다의 지난 월드 행렬(g_SwPrevInstanceWorlds t15)
        hashed_string _swVisibleInstanceIDs{ "SwVisibleInstanceIDs" }; ///< 컬링이 만든 가시 인스턴스 ID 목록(g_SwVisibleInstanceIDs)
        hashed_string _swMaterials{ "SwMaterials" };                   ///< 배치의 머티리얼 데이터 구조 버퍼(g_SwMaterials). 배치마다 등록한다
        hashed_string _swLights{ "SwLights" };                         ///< 씬 라이트 구조 버퍼(lighting.hlsli g_SwLights). 패스당 한 번 건다
        hashed_string _swBatches{ "SwBatches" };                       ///< 씬 배치 표(g_SwBatches). 패스당 한 번 걸고 드로우는 배치 번호만 넘긴다
        hashed_string _swLightGrid{ "SwLightGrid" };                   ///< 뷰마다의 라이트 그리드(lighting.hlsli g_SwLightGrid t12). CPU · GPU 생산자 공통
        hashed_string _swLightProbes{ "SwLightProbes" };               ///< 라이트 프로브 SH9(lighting.hlsli g_SwLightProbes t13). 볼륨이 있는 프레임에만 건다
        hashed_string _swVertexAnimation{ "SwVertexAnimation" };       ///< 정점 애니메이션(VAT) 표(g_SwVertexAnimation). 패스당 한 번 건다

        /** @brief PassCB 필드의 셰이더 이름입니다. */
        const hashed_string& get( PassConstant constant ) const { return _arrConstant[constant]; }
        /** @brief 번호가 붙은 필드 묶음(캐스케이드 · 그레이딩)에서 @p first 부터 @p offset 번째 필드의 이름입니다. 묶음 크기는 부르는 쪽이 `PassConstantInfo::getRunLength` 로 맞춘다. */
        const hashed_string& get( PassConstant first, uint32 offset ) const
        {
            const uint32 index = static_cast<uint32>( first ) + offset;
            SW_ASSERT( index < kEnumCount<PassConstant> );
            return _arrConstant[static_cast<PassConstant>( index )];
        }

    private:
        static EnumArray<PassConstant, hashed_string> makeConstantNames()
        {
            EnumArray<PassConstant, hashed_string> arrName{};
            for ( const PassConstant constant : EnumRange<PassConstant>{} )
                arrName[constant] = hashed_string( shaderslot::kPassConstantNames[constant] );
            return arrName;
        }
    };

    /**
     * @brief 프로세스 전역 PassConstantNames 를 반환합니다.
     * @details 함수 지역 static 이라 첫 호출 때 한 번만, 스레드 안전하게 만들어진다. 전역 정적
     *          객체로 두면 문자열 레지스트리보다 먼저 초기화될 수 있다.
     */
    inline const PassConstantNames& passConstantNames()
    {
        static const PassConstantNames s_names{};
        return s_names;
    }
} // namespace sw
