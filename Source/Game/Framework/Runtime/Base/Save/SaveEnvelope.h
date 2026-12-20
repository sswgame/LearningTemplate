/**
 * @file SaveEnvelope.h
 * @brief 세이브 목적(`SerializePurpose::SaveGame`)으로 찍은 봉투 형식입니다 — 목적을 형식에 실어 다른 목적의 바이트가 세이브 길로 들어오지 못하게 합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

namespace sw
{
    /**
     * @struct SaveBody
     * @brief 세이브 목적으로 직렬화한 봉투의 머리 뒤 섹션들입니다. 만드는 길은 `GameStateSnapshot::writeSaveBody` 하나다.
     * @details 같은 틱의 세이브 봉투가 여럿이면(미니게임 진입 직전 자동 저장 · 덮인 씬 사본) 본문 하나를 `GameStateSnapshot::wrapSaveEnvelope` 로 칸 스택만 달리 감싼다.
     */
    struct SaveBody
    {
        vector<uint8> _bytes;
    };

    /**
     * @struct SaveEnvelope
     * @brief 세이브 슬롯에 그대로 쓸 수 있는 봉투와 그 플레이 시간입니다(`AutosaveController::saveCaptured` 가 받는다).
     * @details shortcut: 집합체라 바이트만 넣어 만들 수 있다(테스트가 쓴다). 운영 코드의 만드는 길은 `GameStateSnapshot::wrapSaveEnvelope` 하나이고, 길이 늘면 생성자를 막는다.
     */
    struct SaveEnvelope
    {
        vector<uint8> _bytes;
        float64       _playTime{ 0.0 }; ///< 슬롯 기록에 실리는 플레이 시간(초) — 머리의 값과 같다
    };
} // namespace sw
