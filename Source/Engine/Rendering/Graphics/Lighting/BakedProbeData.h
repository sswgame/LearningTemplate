/**
 * @file BakedProbeData.h
 * @brief 프로브 컴포넌트(라이트 프로브 볼륨 · 반사 프로브)가 쥐는 읽은 베이크 데이터와 그 개정 번호입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /**
     * @class BakedProbeData
     * @brief 베이크 에셋 하나(`LightProbeGrid` · `ReflectionProbeAsset`)를 읽어 들고, 내용이 바뀔 때마다 개정 번호를 올립니다.
     * @details 개정 번호는 컴포넌트 번호와 함께 내용을 가리는 열쇠다 — 같으면 프로브 버퍼 원소를 다시 펼치지 않는다(`LightProbeElementBuilder`).
     *          @p TProbeAsset 은 `clear()` 와 공유 캐시(`SharedAssetCache<TProbeAsset>`)를 갖고, 읽은 값은 검증까지 마친 것이어야 한다.
     *          놓인 자리가 지금 컴포넌트와 맞는지(격자 모양 · 찍은 위치)는 종류마다 달라 컴포넌트가 `assignIfFits` 에 넘긴다.
     */
    template <typename TProbeAsset>
    class BakedProbeData
    {
    public:
        /** @brief 읽은 데이터입니다(비었으면 베이크하지 않았거나 읽지 못했다). */
        const TProbeAsset& get() const { return _data; }
        /** @brief 데이터를 바꿀 때마다 오르는 번호입니다. */
        uint32 getRevision() const { return _revision; }

        /**
         * @brief 베이크 도구가 넘긴 데이터를 검증하고, @p fits 가 지금 컴포넌트에 맞다고 하면 받아 듭니다. 아니면 바꾸지 않고 그 까닭을 돌려준다(로그는 부르는 쪽이 남긴다).
         * @param fits 검증을 지난 데이터가 놓인 자리(격자 모양 · 찍은 위치)와 맞는지 보는 함수
         * @param pMismatchReason 맞지 않을 때의 오류 문장(문자열 리터럴)
         */
        template <typename TFits>
        [[nodiscard]] expected<void> assignIfFits( TProbeAsset&& data, const TFits& fits, const utf8* pMismatchReason )
        {
            expected<void> valid = ValidationContext::validateToExpected( data, {} );
            if ( valid.has_value() == false )
                return valid;
            if ( fits( data ) == false )
                return unexpected( Error{ Error::Type::InvalidArgument, pMismatchReason } );
            _data = std::move( data );
            ++_revision;
            return {};
        }

        /**
         * @brief @p path 의 데이터를 공유 캐시에서 다시 받습니다. 경로가 비면 비우고 성공이다. 읽지 못하면 빈 채로 오류를 돌려준다(까닭은 캐시의 로더가 남긴다).
         * @details 씬 · 셀의 미리 읽기가 같은 캐시에 붙들어 두므로 플레이 중에 짓는 셀이 파일을 읽지 않는다. 베이크 · 실시간 캡처가 갈아 끼우는 자리라(`assignIfFits`) 사본을 든다.
         */
        [[nodiscard]] expected<void> reload( const AssetRef<TProbeAsset>& path )
        {
            // 아래의 읽기 · 비우기가 모두 데이터를 바꾼다 — 갈래마다 올리지 않고 들어올 때 한 번 올린다.
            ++_revision;
            _data.clear();
            if ( path.empty() )
                return {};
            const shared_ptr<const TProbeAsset> pShared = path.load().snapshot();
            if ( pShared == nullptr )
                return unexpected( Error{ Error::Type::InvalidArgument, "probe data is missing or invalid" } );
            _data = *pShared;
            return {};
        }

    private:
        TProbeAsset _data{};
        uint32      _revision{ 0 };
    };
} // namespace sw
