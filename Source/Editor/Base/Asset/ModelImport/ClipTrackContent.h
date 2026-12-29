/**
 * @file ClipTrackContent.h
 * @brief 원본 모델 곁 데이터(`<모델>.clips.json`)의 클립 하나 내용입니다. 임포터의 읽기 · 쓰기(`ModelImportAnimation`)와 트랙 편집 모델이 함께 씁니다.
 * @details 임포터 헤더는 cgltf 를 끌어와 따로 둔다.
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"

#include "Engine/Animation/AnimationClip.h"

namespace sw::editor
{
    /** @brief 클립 하나의 곁 데이터(반복 · 알림 · 커브)입니다. 편집 모델에서는 되돌리기 한 단계의 값이기도 합니다. */
    struct ClipTrackContent
    {
        vector<AnimationNotifyEvent> _listNotify; ///< 파일에 적힌 순서(시각순이 아니다 — 임포트가 시각순으로 넣는다)
        vector<AnimationClipCurve>   _listCurve;  ///< 곡선마다 키는 시각 오름차순
        optional<LoopMode>           _loopMode;   ///< 적지 않았으면 값이 없다(원본 클립의 기본). `Once` 또는 `Loop` 다
    };
} // namespace sw::editor
