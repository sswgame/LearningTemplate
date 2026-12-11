/**
 * @file SceneTransformWrite.h
 * @brief 배치 트랜스폼 쓰기 한 건(`SceneTransformWrite`)입니다. 쓰기 목록만 드는 헤더(물리 씬)가 계층 헤더 전체를 끌지 않게 따로 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Object/Component/SceneTransformPage.h"

#include "Foundation/Object/ComponentHandle.h"

namespace sw
{
    class SceneComponent;

    /**
     * @struct SceneTransformWrite
     * @brief 배치 트랜스폼 쓰기 한 건입니다. 어느 컴포넌트에 어느 로컬 값을 쓸지 담습니다.
     * @details `GameObjectManager::applyTransformBatch` 가 받는다. 컴포넌트마다 세터를 부르는 대신 한 프레임의 쓰기를
     *          모아 워커에 나눈다. 유니티의 `TransformAccessArray` 와 `IJobParallelForTransform`, 언리얼 ISM 의
     *          `BatchUpdateInstancesTransforms` 에 해당한다. 세터 하나가 약 24 ns 이므로 큐브 8000 개에 세터 둘이면
     *          프레임당 380 us 가 들고, 이는 8000 개 규모에서 게임 스레드의 가장 큰 항목이다.
     */
    struct SceneTransformWrite
    {

        ComponentHandle _handle;
        /**
         * @brief 틱 큐 전용입니다. 세터가 자기 자신을 기록합니다. 바깥에서 주는 배치는 비워 두고, 핸들로 대상을 찾습니다.
         * @details 큐에 쌓인 건은 같은 `tick()` 호출 안에서 적용되고 그 사이 컴포넌트는 해제되지 않는다(파괴는 틱 밖에서만 메모리를
         *          해제한다). 그래서 핸들로 다시 찾을 필요가 없고, 슬롯 테이블, 오브젝트, 컴포넌트 목록에서 생기는 캐시 미스 세 번이 사라진다.
         *          삭제 대기 여부는 적용하는 쪽이 확인한다.
         */
        SceneComponent* _pTarget{ nullptr };
        float3          _localPosition{};
        float3          _localRotation{};
        float3          _localScale{ 1.0f, 1.0f, 1.0f };
        uint8           _bSetPosition{ SW_FALSE };
        uint8           _bSetRotation{ SW_FALSE };
        uint8           _bSetScale{ SW_FALSE };
        /** @brief 쓸 값의 비트 조합을 반환합니다(`SceneTransformPage::LocalValueBit`). */
        uint8 getValueMask() const
        {
            return static_cast<uint8>( ( _bSetPosition != SW_FALSE ? SceneTransformPage::kLocalPosition : 0u ) |
                                       ( _bSetRotation != SW_FALSE ? SceneTransformPage::kLocalRotation : 0u ) |
                                       ( _bSetScale != SW_FALSE ? SceneTransformPage::kLocalScale : 0u ) );
        }
        /** @brief 비트 하나가 가리키는 값을 반환합니다. */
        const float3& getValue( uint8 bit ) const
        {
            return ( bit == SceneTransformPage::kLocalPosition ) ? _localPosition : ( bit == SceneTransformPage::kLocalRotation ) ? _localRotation
                                                                                                                                  : _localScale;
        }
        /** @brief 비트 하나의 값을 넣고 쓸 값으로 표시합니다. */
        void setValue( uint8 bit, const float3& value )
        {
            if ( bit == SceneTransformPage::kLocalPosition )
            {
                _localPosition = value;
                _bSetPosition  = SW_TRUE;
            }
            else if ( bit == SceneTransformPage::kLocalRotation )
            {
                _localRotation = value;
                _bSetRotation  = SW_TRUE;
            }
            else
            {
                _localScale = value;
                _bSetScale  = SW_TRUE;
            }
        }
    };
} // namespace sw
