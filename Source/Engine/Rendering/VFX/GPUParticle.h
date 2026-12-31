/**
 * @file GPUParticle.h
 * @brief 입자 하나의 렌더 입력 형식 `GPUParticle` 입니다. CPU 시뮬레이션과 GPU 시뮬레이션이 같은 형식을 냅니다.
 * @details 선언은 셰이더와 C++ 가 함께 컴파일하는 vfx_simulate.hlsli 하나다(float4 넷, 구조 버퍼의 한 원소). 좌표는 시뮬레이션 공간입니다(월드 변환은 그리는 쪽이 방출기 행렬로 합니다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "shared/binding/binding_slots.hlsli"
#include "shared/effects/vfx_module_math.hlsli"
#include "shared/effects/vfx_simulate.hlsli"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct VFXEmitterDef;

    /**
     * @brief 방출기 안에서 입자를 그리는 순서입니다(`VFXEmitterDef::_sortMode`). 알파 블렌드 빌보드만 쓴다 — 더하기 블렌드는 순서와 무관하고, 띠는 태어난 순서가 모양이다.
     * @details 언리얼 나이아가라 렌더러의 `SortMode`(ViewDepth · ViewDistance), 유니티 `ParticleSystemRenderer.sortMode`(Distance · OldestInFront · YoungestInFront),
     *          Godot `draw_order`(View Depth · Lifetime · Reverse Lifetime) 자리다. 나이 순서는 수명 비율(`GPUParticle::_rotationLife.y`)로 잰다.
     */
    ENUM()
    enum class VFXSortMode : uint8
    {
        None,          ///< 풀 순서 그대로(정렬 비용 없음)
        ViewDepth,     ///< 그리는 뷰에서 먼 입자부터 — 뷰마다 순서가 다르다
        OldestFirst,   ///< 수명 비율이 큰(오래된) 입자부터 — 어린 입자가 위에 보인다
        YoungestFirst, ///< 수명 비율이 작은(어린) 입자부터 — 오래된 입자가 위에 보인다
    };

    /**
     * @brief 빌보드 사각형이 향하는 쪽입니다(`VFXSpriteDef::_alignment`). 띠 · 메시는 쓰지 않는다.
     * @details 언리얼 Niagara 스프라이트 렌더러의 Alignment(Unaligned · VelocityAligned)와 FacingMode(CustomFacingVector), 유니티 Render Alignment(View · Stretched Billboard · Horizontal Billboard) 자리다.
     *          값은 particle.hlsl 플래그의 비트 2 · 3 으로 간다(`VFXParticleRenderer::kRootFlagAlignmentShift`). 셰이더 `kParticleAlignment*` 와 같은 정의(binding_slots.hlsli)다.
     */
    ENUM()
    enum class VFXSpriteAlignment : uint8
    {
        FaceCamera      = SW_PARTICLE_ALIGNMENT_FACE_CAMERA,      ///< 카메라를 본다. 회전은 화면 평면에서 돈다
        VelocityStretch = SW_PARTICLE_ALIGNMENT_VELOCITY_STRETCH, ///< 화면에 비친 속도 방향으로 눕고, 그 방향으로 속력 × `_velocityStretch` 만큼 늘어난다(빗줄기 · 불똥)
        Horizontal      = SW_PARTICLE_ALIGNMENT_HORIZONTAL,       ///< 월드 위쪽을 보는 바닥 평면(물결 · 충격파 고리). 회전은 위쪽 축으로 돈다
    };

    /**
     * @brief 빌보드 그리기 방식입니다(`VFXEmitterDef::_sprite`): 정렬, 플립북(서브 UV), 소프트 파티클.
     * @details 언리얼 Niagara 스프라이트 렌더러의 Alignment · SubImage Size · SubUV Blending 과 머티리얼 DepthFade 자리다. 시뮬레이션과 무관한 그리기 값이라
     *          방출기 데이터에서 입자 그리기(`GPUParticleBatch`)까지 이 묶음 그대로 가고, 렌더러가 방출기마다 그리기 기록 한 칸(particle.hlsl `ParticleDrawData`)으로 올린다.
     *          플립북 프레임은 수명 비율 × 칸 수다(유니티 Texture Sheet Animation 의 Whole Sheet, 언리얼 SubUV Animation 의 Linear 기본값). 칸은 왼쪽 위부터 행 우선이다.
     */
    REFLECT()
    struct SW_API VFXSpriteDef
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Which way the billboard quad faces" )
        VFXSpriteAlignment _alignment{ VFXSpriteAlignment::FaceCamera };
        PROPERTY( Tooltip = "Cross-fade each flipbook frame into the next" )
        bool _bSubImageBlend{ false };
        PROPERTY( Min = 0.0, Units = s, Tooltip = "VelocityStretch only: extra length along the velocity per metre per second of speed" )
        float32 _velocityStretch{ 0.0f };
        PROPERTY( Min = 1, Tooltip = "Flipbook columns in the texture (1 = no flipbook)" )
        uint32 _subImageColumns{ 1 };
        PROPERTY( Min = 1, Tooltip = "Flipbook rows in the texture (1 = no flipbook)" )
        uint32 _subImageRows{ 1 };
        PROPERTY( Min = 0.0, Units = m, Tooltip = "Fade the particle out over this distance in front of the scene depth (0 = hard edge)" )
        float32 _softFadeDistance{ 0.0f };

        /** @brief 칸이 모두 기본값이면 true 입니다(빌보드가 아닌 방출기는 이 묶음을 쓰지 않는다). */
        [[nodiscard]] bool isDefault() const;
    };

    /// @brief 입자 하나의 렌더 입력입니다. 선언은 vfx_simulate.hlsli 의 `GPUParticle` 하나다(셰이더와 같은 글).
    using GPUParticle = shadermath::GPUParticle; // NOLINT(readability-redundant-qualified-alias) — 이 헤더의 주 형식 선언이다(린트 folder-layout 이 파일 이름과 같은 형식 선언을 찾는다. using 선언은 선언으로 세지 않는다)

    /**
     * @struct VFXEmitterUserValues
     * @brief 사용자 파라미터(`VFXUserParameterDef`)를 방출기의 묶음으로 푼 값입니다. 커브가 낸 색 · 크기에 곱합니다. CPU · GPU 시뮬레이션이 같은 식을 씁니다.
     * @details 시뮬레이션 상태가 아니라 렌더 출력에 곱하므로 값을 바꿔도 일정과 난수가 그대로다. 재생 중에 바꾸면 살아 있는 입자까지 바로 따른다.
     */
    struct VFXEmitterUserValues
    {
        float4  _tint{ 1.0f, 1.0f, 1.0f, 1.0f }; ///< 입자 색에 곱한다
        float32 _sizeScale{ 1.0f };              ///< 입자 크기에 곱한다
    };

    /**
     * @struct VFXForceEnvironment
     * @brief 방출기가 이번 프레임에 읽은 씬의 바람 · 힘장(월드)입니다. `VFXForceDef` 의 배율이 0 인 방출기는 비어 있다. CPU · GPU 시뮬레이션이 `VFXModuleMath` 한 식으로 먹인다.
     */
    struct VFXForceEnvironment
    {
        vector<shadermath::VFXForceField> _listForce{};    ///< `SW_VFX_MAX_FORCE_FIELD` 개까지
        float3                            _windVelocity{}; ///< 방출기 자리의 바람 속도(m/s)
    };

    /**
     * @struct VFXGPURunToken
     * @brief GPU 방출기 재생 한 번의 정체성입니다(칸이 없다 — 주소가 정체성이다). 방출기가 재생마다 새로 만들고 요청에 실어 보낸다.
     * @details 렌더 스레드(`VFXGPUSimulation`)는 이 주소를 GPU 상태 열쇠로 쓰고 상태가 사는 동안 토큰을 들어, 주소가 다른 재생에 다시 쓰이지 않는다.
     *          프로세스 번호 발급기(정적 원자 칸) 대신이다 — 언리얼 `FRenderResource` 가 GPU 자원을 객체 수명에 묶는 것과 같은 자리.
     */
    struct VFXGPURunToken
    {
    };

    /**
     * @struct VFXGPUEmitterRequest
     * @brief GPU 시뮬레이션 방출기 하나가 렌더 스레드에 싣는 요청입니다(`VFXGPUEmitter::updateRequest` → `GPUParticleBatch` → `VFXGPUSimulation`).
     * @details 입자는 싣지 않는다 — 렌더 스레드가 같은 시계(`VFXEmitterClock`)로 일정을 다시 만들어 `_stepCount` 까지 돌린다. 단계 수가 누적값이라
     *          렌더 스레드가 패킷을 건너뛰어도 남은 단계를 다음 프레임에 돌아 같은 결과에 닿는다.
     */
    struct VFXGPUEmitterRequest
    {
        shared_ptr<const VFXEmitterDef>  _pDef;                  ///< 방출기 데이터(공유 — 게임 스레드가 놓아도 렌더 스레드가 읽는다)
        shared_ptr<const VFXGPURunToken> _pRunToken;             ///< 재생 한 번의 정체성. 다시 재생하면 새 토큰이다(렌더 스레드가 GPU 상태를 새로 만든다)
        uint64                           _seed{ 0 };             ///< 방출기 씨앗(`VFXCPUSimulation` 과 같은 값)
        uint64                           _stepCount{ 0 };        ///< 이 재생에서 지금까지 돈 고정 단계 수(누적)
        float32                          _spawnScale{ 0.0f };    ///< 게임 스레드 시계의 생성 배율(`VFXEmitterClock::getSpawnScale`) — 렌더 스레드 시계가 같은 일정을 얻는다
        VFXEmitterUserValues             _userValues{};          ///< 이번 프레임의 사용자 값(렌더 출력에 곱한다)
        float4x4                         _emitterToSimulation{}; ///< 새 입자의 위치 · 속도를 시뮬레이션 공간으로 옮기는 행렬(`VFXCPUSimulation::setEmitterTransform` 과 같은 값 — 로컬 공간은 단위)
        VFXForceEnvironment              _environment{};         ///< 이번 프레임의 바람 · 힘장(밀린 단계에도 같은 값)
    };
} // namespace sw
