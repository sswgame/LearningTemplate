/**
 * @file CachedMaterialInstance.h
 * @brief 캐시에서 경로로 잡은 머티리얼과, 쥔 쪽만 값을 쓰는 인스턴스의 한 쌍입니다. 환경 컴포넌트 · 메시 입자 · 임포스터가 쓴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Rendering/Graphics/Material/MaterialCache.h"

namespace sw
{
    class MaterialInstance;

    /**
     * @class CachedMaterialInstance
     * @brief 머티리얼 캐시에서 경로로 잡은 머티리얼과, 쥔 쪽이 값을 싣는 자기 몫의 인스턴스입니다. 해제는 `release` 하나로 합니다.
     * @details 엔진 서비스가 없으면(CPU 테스트) 아무것도 잡지 않고 `getMaterial` 이 nullptr 를 반환한다. 그리는 쪽은 씬 기본 머티리얼로 대체한다.
     *          인스턴스는 쥔 쪽만 값을 쓰므로 컴포넌트의 틱에서 값을 바꿔도 된다.
     */
    class SW_API CachedMaterialInstance
    {
    public:
        CachedMaterialInstance();
        ~CachedMaterialInstance();

        CachedMaterialInstance( const CachedMaterialInstance& )            = delete;
        CachedMaterialInstance& operator=( const CachedMaterialInstance& ) = delete;

        /** @brief @p path 의 머티리얼을 잡고 새 인스턴스를 만듭니다. 이미 잡은 것은 먼저 놓습니다. 잡았으면 true 입니다. */
        bool acquire( string_view path );
        /** @brief 인스턴스와 머티리얼을 놓습니다. 멱등입니다. */
        void release();

        Material*                           getMaterial() const { return _materialHandle.get(); }
        const shared_ptr<MaterialInstance>& getInstance() const { return _instance; }

        /** @brief 인스턴스의 float4 값을 씁니다. 인스턴스가 없으면 아무것도 하지 않습니다. */
        void setVector( const hashed_string& name, const float4& value );
        /** @brief 인스턴스의 텍스처를 에셋 경로로 겁니다. 경로가 비었거나 인스턴스가 없으면 아무것도 하지 않습니다. */
        void setTexture( const hashed_string& name, string_view texturePath );

    private:
        MaterialCache::Handle        _materialHandle; ///< 인스턴스보다 먼저 선언해 인스턴스가 먼저 사라진다
        shared_ptr<MaterialInstance> _instance;
    };
} // namespace sw
