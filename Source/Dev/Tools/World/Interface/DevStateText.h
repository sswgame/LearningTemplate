/**
 * @file DevStateText.h
 * @brief 개발 구성에만 있는 칸(`TypeInfo::_listDevProperty` — `PROPERTY( CustomSave )` · `PROPERTY( NoSave )` 단독)의 값을 사람이 읽는 글로 바꿉니다.
 * @details 이 칸들은 병합 목록에 없어 `forEachProperty` 로는 나오지 않는다. `object.dump` 와 에디터 인스펙터의 "Dev State" 가 이것 하나를 함께 쓴다. DevTools 에 있어 배포 구성에는 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

namespace sw
{
    struct PropertyInfo;
    struct TypeInfo;

    /**
     * @struct DevStateText
     * @brief 파일 머리말 참고(전부 static).
     */
    struct SW_DEV_TOOLS_API DevStateText
    {
        /** @brief 형식 @p type 과 그 기반의 개발 구성 칸을 기반 → 파생 차례로 @p outListProperty 에 채웁니다(저장 공간을 다시 쓴다). 가리키는 곳은 형식 정보의 수명이다. */
        static void collectProperties( const TypeInfo& type, vector<const PropertyInfo*>& outListProperty );
        /**
         * @brief 객체 @p pInstance 의 개발 구성 칸 @p prop 의 값 글입니다. 컨테이너 · 구조체는 첫 줄이 개수 · 형식 이름이고 원소 · 칸이 줄마다 들여 쓰여 이어진다.
         * @details 포인터 · shared_ptr 는 따라가지 않아(남의 값) `<형식>` 이다. 칸 하나의 줄 수는 `gv_devStateMaxLines` 에서 끊고 끊었다고 적는다.
         */
        static string formatProperty( const PropertyInfo& prop, const void* pInstance );
    };
} // namespace sw
