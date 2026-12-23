/**
 * @file CharacterSurfaceBinding.h
 * @brief 몸 표면 상태(`CharacterSurfaceState` — 젖음 · 흙 · 피 · 찢김)를 부품의 머티리얼 파라미터와 UV 마스크 텍스처로 옮깁니다.
 * @details 상태는 숫자와 마스크일 뿐이라 그리려면 머티리얼에 올라가야 한다. 이 파일이 이름 규칙(머티리얼이 선언해야 읽히는 파라미터 이름)과 올리는 일을 맡는다.
 *          - 채널 스칼라 `_surface<채널>`: 모든 영역에서 가장 큰 값(캐릭터 전체의 젖음 · 흙 정도).
 *          - 영역 벡터 `_surfaceRegion<영역>Chunk<덩어리>`: 영역의 채널 값을 채널 순서로 네 개씩 묶은 float4(덩어리 0 은 채널 0..3). 영역 번호는 피팅 표의 영역 순서다.
 *          - 마스크 텍스처 `_surfaceMask<n>`: 부품의 UV 공간 마스크(맞은 위치 스탬프 · 찢김)를 채널 표의 maskSlot 순서로 네 채널씩 RGBA 에 담는다(웹의 머티리얼 텍스처 수 상한).
 *            CPU 텍스처(`TextureCache::createCPUTexture`, 경로 `cpu/surface/…`)이고 값은 최댓값을 255 로 둔다. 영역 전체에 걸린 값(`computeFloorValue`)은 바닥으로 깔린다.
 *            마스크가 있는 채널이 하나도 쓰이지 않으면 만들지 않는다. 마스크가 바뀌면 같은 텍스처의 픽셀만 갈아 끼운다.
 *          머티리얼이 선언하지 않은 이름은 인스턴스 덮어쓰기로만 남고 그려지는 데는 영향이 없다(염색 파라미터와 같다). 파라미터를 읽어 그리는 머티리얼 셰이더는 따로 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Character/Fit/CharacterSurfaceState.h"

namespace sw
{
    class MaterialInstance;
    class MeshComponent;

    /** @brief 표면 상태가 머티리얼에 올라갈 때 쓰는 이름 규칙입니다(전부 static). 머티리얼 에셋이 같은 이름을 선언한다. */
    struct SW_GAME_API SurfaceParameterNames
    {
        /** @brief 영역 벡터 하나에 묶는 채널 수입니다(float4). */
        static constexpr uint32 kChannelsPerVector = 4;

        /** @brief 채널 스칼라(모든 영역의 최댓값) 이름 `_surface<채널>` 입니다. */
        static hashed_string makeChannel( const hashed_string& channel );
        /** @brief 마스크 텍스처 파라미터 이름 `_surfaceMask<장>` 입니다. */
        static hashed_string makeMaskPack( uint32 pack );
        /** @brief 영역 벡터 이름 `_surfaceRegion<영역>Chunk<덩어리>` 입니다. */
        static hashed_string makeRegion( uint32 region, uint32 chunk );
        /** @brief 마스크 텍스처 경로의 앞부분(`surface/<주인>/<부위>/mask<장>_`)입니다.번호는 텍스처 캐시가 붙인다(`TextureCache::makeUniqueCPUTexturePath` — 놓인 경로를 다시 쓰지 않는다). 주인 id 만으로 지으면 id 를 다시 쓰는 범위(엔진 없이 선 매니저 · 다음 체인 단계)에서 앞 텍스처와 경로가 겹쳤다. */
        static string makeMaskTextureStem( uint64 ownerKey, uint32 part, uint32 pack );
    };
} // namespace sw

namespace sw
{
    /**
     * @class CharacterSurfaceBinding
     * @brief 표면 상태를 머티리얼 인스턴스에 올리고, 마스크 CPU 텍스처를 쥐고 있다가 놓습니다. 외형 컴포넌트 하나가 하나 가집니다.
     */
    class SW_GAME_API CharacterSurfaceBinding
    {
    public:
        CharacterSurfaceBinding() = default;
        /** @brief 쥔 마스크 텍스처를 놓습니다. */
        ~CharacterSurfaceBinding();
        CharacterSurfaceBinding( const CharacterSurfaceBinding& )            = delete;
        CharacterSurfaceBinding& operator=( const CharacterSurfaceBinding& ) = delete;

        /** @brief 메시 컴포넌트의 머티리얼 인스턴스입니다. 없으면 메시의 머티리얼에서 새로 만들어 건다. 머티리얼이 없으면 nullptr 입니다. */
        static MaterialInstance* getOrCreateMaterialInstance( MeshComponent& mesh );
        /** @brief 채널 스칼라와 영역 벡터를 인스턴스에 올립니다. 파라미터 이름은 채널 · 영역 수가 바뀔 때만 다시 짓는다(표면이 바뀌는 프레임마다 부품 메시 수만큼 불린다). */
        void applyValues( const CharacterSurfaceState& state, MaterialInstance& instance );
        /**
         * @brief 부품의 마스크 텍스처를 만들거나(처음) 갈아 끼우고(마스크나 바닥값이 바뀌었으면) 인스턴스의 마스크 파라미터에 겁니다.
         * @param ownerKey 이 캐릭터의 키(오브젝트 번호 같은, 캐릭터마다 다른 값)입니다. 텍스처 경로가 겹치지 않게 한다.
         */
        void applyMasks( uint64 ownerKey, const CharacterSurfaceState& state, uint32 part, MaterialInstance& instance );
        /** @brief 마스크 텍스처의 채널 하나에 담는 것입니다. `_pMask` 가 비면 그 칸은 0 입니다. */
        struct MaskSlot
        {
            const SurfaceMask* _pMask{ nullptr };
            float32            _maxValue{ 0.0f };
            float32            _floor{ 0.0f }; ///< 몸 전체에 걸린 값
        };

        /** @brief 사각형 [@p rectMin, @p rectMax) 의 칸마다 값(도장과 바닥 가운데 큰 것, 최댓값 → 255)을 둔 RGBA8 픽셀을 만듭니다(비우고 채움, 행 우선). */
        static void makeMaskPixels( const MaskSlot ( &arrSlot )[SurfaceChannelDef::kMaskSlotsPerTexture], uint32 resolution, const int2& rectMin, const int2& rectMax,
                                    vector<uint8>& outListPixel );
        /** @brief 쥔 마스크 텍스처를 모두 놓습니다. */
        void releaseTextures();

    private:
        /** @brief 만들어 둔 마스크 텍스처 하나입니다. */
        struct MaskTexture
        {
            string        _path{};
            hashed_string _parameter{}; ///< 마스크 파라미터 이름(`SurfaceParameterNames::makeMaskPack`) — 표면이 바뀌는 프레임마다 다시 짓지 않게 만들 때 한 번 짓는다
            uint32        _part{ 0 };
            uint32        _pack{ 0 };
            uint64        _revision{ 0 }; ///< 올린 마스크 번호의 합(번호는 늘기만 해 하나라도 바뀌면 합이 바뀐다)
            float32       _arrFloor[SurfaceChannelDef::kMaskSlotsPerTexture]{};
        };

        /** @brief 파라미터 이름 표(`_listChannelName` · `_listRegionName`)를 채널 · 영역 · 덩어리 수에 맞춥니다. 같으면 아무것도 하지 않는다. */
        void populateParameterNames( const vector<SurfaceChannelDef>& listChannel, uint32 regionCount, uint32 chunkCount );

    private:
        vector<MaskTexture>   _listMaskTexture;
        vector<hashed_string> _listChannelSource;     ///< `_listChannelName` 을 지은 채널 이름(표가 낡았는지 본다)
        vector<hashed_string> _listChannelName;       ///< 채널 스칼라 이름 `_surface<채널>`(채널 순서)
        vector<hashed_string> _listRegionName;        ///< 영역 벡터 이름(영역 × 덩어리, 자리 = 영역 * 덩어리 수 + 덩어리)
        uint32                _regionChunkCount{ 0 }; ///< `_listRegionName` 을 지은 덩어리 수
        vector<float32>       _listValueScratch;      ///< `applyValues` 의 영역 값 재사용 버퍼
    };
} // namespace sw
