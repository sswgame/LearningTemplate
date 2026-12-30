/**
 * @file AnimationDebugState.h
 * @brief 애니메이션 진단 상태 — 그래프 상태 · 상태 시각 · 층(몸 부위)마다의 클립 · 가중치 · 섞임 · 이번 프레임 알림 · 커브 · 루트 모션 · 스프라이트 프레임입니다(되감기 기록 · 패널 · 디버그 HUD 가 읽는다).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    /** @brief 층 하나에서 지금 섞이는 클립 하나입니다. */
    struct AnimationDebugClip
    {
        hashed_string _name;           ///< 애니메이터의 클립 이름(블렌드 스페이스 · 포즈 노드는 안의 표본 · 입력 클립)
        float32       _weight{ 0.0f }; ///< 층 안의 몫(합 1)
    };

    /**
     * @struct AnimationDebugLayer
     * @brief 층(몸 부위) 하나의 지금 재생입니다. 목록 차례가 얹는 차례라 뒤 층이 자기 마스크의 본을 덮고, 어느 마스크에도 없는 본(상체 마스크면 하체)은 앞 층의 것입니다.
     */
    struct SW_API AnimationDebugLayer
    {
        hashed_string              _name; ///< 기본 층은 "Base", 그래프 레이어는 그 이름, 코드 레이어는 클립 이름, 시퀀서 덮어쓰기는 "Sequencer"
        hashed_string              _mask; ///< 본 마스크 이름(코드 레이어는 마스크 루트 본). 비었으면 모든 본
        hashed_string              _from; ///< 지금 상태(클립). 섞이는 중이면 이전 것
        hashed_string              _to;   ///< 섞여 들어오는 상태. 섞이는 중이 아니면 비었다
        vector<AnimationDebugClip> _listClip;
        float32                    _weight{ 1.0f };        ///< 앞 층 위에 얹는 가중치
        float32                    _blendAlpha{ 0.0f };    ///< `_to` 의 몫(0..1)
        float32                    _fadeRemaining{ 0.0f }; ///< 섞임이 끝나기까지(초)

        /** @brief 클립의 몫을 더합니다(두 상태가 같은 클립을 쓰면 합친다). */
        void addClip( const hashed_string& clipName, float32 weight );
        /** @brief `Walk 65% + Run 35%` 꼴의 클립 목록 글입니다. */
        string makeClipText() const;
        /** @brief `Walk -> Run 35% (0.13 s)` 꼴의 섞임 진행 글입니다. 섞이는 중이 아니면 빈 글입니다. */
        string makeTransitionText() const;
    };

    /**
     * @struct AnimationDebugState
     * @brief 단계 일(`AnimationPhaseTaskTable::_debugState`) · 스프라이트 애니메이터가 채웁니다. 채우지 않은 칸은 기본값입니다.
     */
    struct AnimationDebugState
    {
        hashed_string               _stateName;         ///< 그래프 상태(없으면 재생 중인 클립)
        vector<AnimationDebugLayer> _listLayer;         ///< 얹는 차례의 층(스켈레탈)
        vector<hashed_string>       _listNotify;        ///< 이번 프레임에 지나간 알림
        vector<hashed_string>       _listCurveName;     ///< 이번 프레임 커브 이름
        vector<float32>             _listCurveValue;    ///< `_listCurveName` 과 나란한 값
        float32                     _stateTime{ 0.0f }; ///< 상태 안 재생 시각(초)
        float3                      _rootMotionTranslation{};
        quaternion                  _rootMotionRotation{};
        optional<int32>             _spriteFrame; ///< 스프라이트 프레임 번호(스켈레탈 · 아직 고르지 않은 프레임은 비어 있다)

        /** @brief 비웁니다(목록의 용량은 둔다 — 고리 버퍼가 프레임마다 다시 쓴다). */
        void reset()
        {
            _stateName = hashed_string{};
            _stateTime = 0.0f;
            _listLayer.clear();
            _listNotify.clear();
            _listCurveName.clear();
            _listCurveValue.clear();
            _rootMotionTranslation = float3{};
            _rootMotionRotation    = quaternion::Identity;
            _spriteFrame           = nullopt;
        }
    };
} // namespace sw
