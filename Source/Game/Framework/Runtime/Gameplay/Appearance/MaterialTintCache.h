/**
 * @file MaterialTintCache.h
 * @brief 색 하나마다 머티리얼 인스턴스 하나를 만들어 나눠 쓰는 캐시입니다. 디렉터가 씬이 늘 보관하는 머티리얼에서 색만 바꾼 외형을 만듭니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Color.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    class Material;
    class MaterialInstance;
    class MeshComponent;

    /**
     * @class MaterialTintCache
     * @brief (부모 머티리얼 · 색) 하나에 인스턴스 하나입니다. 같은 색은 같은 인스턴스를 나눠 써서 배치 키가 갈라지지 않습니다.
     * @details 색만 다른 머티리얼 에셋을 두면 그 에셋은 처음 스폰할 때 게임 스레드에서 올라가고 마지막 것이 사라질 때 내려가 렌더 스레드의 병렬
     *          기록과 겹친다. 인스턴스는 표준 칸 `MaterialStandardProperties::_color` 벡터 매개변수 하나를 바꿉니다. 게임 스레드에서만 씁니다.
     *          캐시는 선형 색 하나로 인스턴스를 찾고 `setLinearColorParameter` 로 싣는다(언리얼 MID 의 `FLinearColor` 벡터 파라미터). 적은 sRGB 색은 `toLinear` 로 푼 뒤 같은 길을 간다.
     */
    class SW_GAME_API MaterialTintCache
    {
    public:
        MaterialTintCache();

        /** @brief @p pMaterial 위에 적은 색 @p color 를 입힌 인스턴스를 찾거나 만듭니다. 머티리얼이 없거나 만들 수 없으면 nullptr 입니다. */
        shared_ptr<MaterialInstance> getOrCreateInstance( Material* pMaterial, const SRGBColor& color ) { return getOrCreateLinearInstance( pMaterial, color.toLinear() ); }
        /** @brief 선형 색(1 넘는 HDR 밝힘 틴트도 된다) @p linearColor 를 입힌 인스턴스입니다. 규칙은 `getOrCreateInstance` 와 같습니다. */
        shared_ptr<MaterialInstance> getOrCreateLinearInstance( Material* pMaterial, const float4& linearColor );
        /**
         * @brief @p mesh 의 머티리얼에서 @p color 인스턴스를 얻어 메시에 겁니다. 머티리얼이 없으면 메시를 그대로 두고 false 입니다.
         * @details 이미 그 인스턴스를 건 메시면 아무 일도 하지 않으므로 프레임마다 불러도 된다 — 쓰는 쪽은 "칠했다" 를 따로 적지 않는다(적은 뒤에 머티리얼이 오거나 바뀌면 색을 잃는다).
         *          한 번만 칠하는 쪽은 결과를 본다.
         */
        [[nodiscard]] bool apply( MeshComponent& mesh, const SRGBColor& color ) { return applyLinear( mesh, color.toLinear() ); }
        /** @brief 선형 색 @p linearColor 판 `apply` 입니다(HDR 효과 색 · 밝힘 틴트). */
        [[nodiscard]] bool applyLinear( MeshComponent& mesh, const float4& linearColor );
        /** @brief 든 인스턴스를 모두 놓습니다. */
        void clear() { _listEntry.clear(); }

    private:
        /** @brief `getOrCreateLinearInstance` 의 몸통입니다. 든 인스턴스의 자리를 돌려주며 다음 `getOrCreate` 전까지만 유효합니다(사본 없이 비교하려는 `applyLinear` 가 쓴다). */
        const shared_ptr<MaterialInstance>* getOrCreate( Material* pMaterial, const float4& linearColor );

        /** @brief 색 하나의 인스턴스입니다. */
        struct Entry
        {
            shared_ptr<MaterialInstance> _instance{};
            float4                       _linearColor{};
        };

    private:
        vector<Entry> _listEntry;
    };
} // namespace sw
