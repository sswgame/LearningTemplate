/**
 * @file SceneTransformWrite.h
 * @brief 배치 트랜스폼 쓰기 한 건(`SceneTransformWrite`)입니다. 쓰기 목록만 드는 헤더(물리 씬)가 계층 헤더 전체를 끌지 않게 따로 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/Component/SceneTransformPage.h"
#include "Engine/World/Object/GameObject/ComponentHandle.h"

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

        /** @brief 쓸 값의 비트 조합을 반환합니다(`SceneTransformPage::LocalValueBit`). */
        SceneTransformPage::LocalValueBit getValueMask() const { return _valueMask; }
        /** @brief 비트 하나가 가리키는 값을 반환합니다. */
        const float3& getValue( SceneTransformPage::LocalValueBit bit ) const { return _arrValue[SceneTransformPage::getLocalValueIndex( bit )]; }
        /** @brief 비트 하나의 값을 넣고 쓸 값으로 표시합니다. */
        void setValue( SceneTransformPage::LocalValueBit bit, const float3& value )
        {
            _arrValue[SceneTransformPage::getLocalValueIndex( bit )] = value;
            _valueMask                                               = EnumUtil::setFlag( _valueMask, bit );
        }

    private:
        float3                            _arrValue[SceneTransformPage::kLocalValueCount]{};     ///< 비트 차례(`getLocalValueIndex`)의 로컬 값입니다
        SceneTransformPage::LocalValueBit _valueMask{ SceneTransformPage::LocalValueBit::None }; ///< 쓸 값의 비트 조합입니다
    };
} // namespace sw
