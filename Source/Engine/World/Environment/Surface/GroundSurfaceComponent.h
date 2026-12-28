/**
 * @file GroundSurfaceComponent.h
 * @brief 캐릭터가 디딘 표면을 프레임마다 한 번 읽어(`SurfaceSample`) 그 종류의 이동 계수를 같은 오브젝트의 캐릭터 컨트롤러에 넘깁니다.
 * @details 눈 · 진흙 · 물에서 걷는 속도가 줄어드는 길이다(`CharacterControllerComponent::applyMoveScale`). 읽은 표면(종류 · 형식 · 법선 · 표면 속도 · 물 깊이)은
 *          진단(`surface.probe` · 감시 값 `Surface.GroundType`)이 그대로 보여 준다 — 이동 디버거가 "왜 느린가" 를 표면 질의와 같은 값으로 설명한다.
 *          질의는 표면 서비스(`SurfaceComponentSubsystem`)가 틱 뒤 게임 스레드에서 한 번에 한다(물리 질의) — 컴포넌트는 칸과 등록만 든다.
 *          같은 프레임에 표본이 먼저 필요한 쪽(지역 접촉)은 `sampleGroundOnce` 로 먼저 읽고, 서비스는 그 프레임에 다시 읽지 않는다. 표면을 읽기만 하고 높이장 · 충돌을 고치지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Environment/Surface/SurfaceSample.h"
#include "Engine/World/Environment/Surface/SurfaceTypeCatalog.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @class GroundSurfaceComponent
     * @brief 디딘 표면의 종류를 읽고 이동 계수를 컨트롤러에 넘깁니다(파일 머리말 참고).
     */
    REFLECT( Category = "Environment", DisplayName = "Ground Surface", Tooltip = "Reads the surface under the character each frame and slows the character controller by its move scale" )
    class SW_API GroundSurfaceComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( GroundSurfaceComponent );

        explicit GroundSurfaceComponent( GameObject& owner );
        ~GroundSurfaceComponent() override = default;

        /** @brief 마지막으로 읽은 표면 종류 이름입니다(디딘 것이 없으면 비어 있다). */
        const hashed_string& getGroundType() const { return _groundType; }
        /** @brief 마지막으로 읽은 표면입니다. `_pType` 는 읽은 그 프레임에만 유효하다(표가 다시 읽힐 수 있다) — 종류는 `getGroundType` 로 본다. */
        const SurfaceSample& getLastSample() const { return _lastSample; }

        /** @brief 이번 프레임에 아직 읽지 않았으면 발 아래를 읽습니다 — 표면 서비스보다 먼저 표본이 필요한 쪽(지역 접촉)이 부른다(틱 뒤 게임 스레드). */
        void sampleGroundOnce();
        /** @brief 표면 서비스의 이번 프레임 차례입니다. 먼저 읽혔으면 깃발만 내리고, 아니면 읽습니다. */
        void finishFrameSample();
        /**
         * @brief @p object 의 발(주 씬 컴포넌트 자리) 아래 @p probeLength 까지의 표면을 표 @p table 로 읽습니다 — 이 컴포넌트의 틱과 개발 명령 `surface.probe` 가 같은 규칙으로 본다.
         *        씬 · 맞은 것이 없으면 false 입니다. 표본의 `_pType` 는 @p table 안을 가리키므로 부르는 쪽이 표를 쥔 동안만 쓴다.
         */
        [[nodiscard]] static bool trySampleUnder( GameObject& object, float32 probeLength, const SurfaceTypeCatalog& table, SurfaceSample& outSample );

    private:
        /** @brief 발 아래를 읽고 이동 계수를 넘깁니다(틱 뒤 게임 스레드). */
        void sampleGround();

    private:
        PROPERTY( Category = "Surface", DisplayName = "Probe Length", Min = 0.05, Units = m, Tooltip = "How far below the feet the ground is looked for" )
        float32 _probeLength{ 0.6f };

        PROPERTY( Transient )
        SurfaceSample                      _lastSample;
        SharedAssetRef<SurfaceTypeCatalog> _surfaceTypes; ///< 기본 표면 종류 표(처음 읽을 때 한 번 받는다 — 프레임마다 경로를 찾지 않는다. `_lastSample._pType` 가 이 표 안을 가리킨다)
        PROPERTY( Transient )
        hashed_string _groundType;
        PROPERTY( Transient )
        uint8                  _bSampledThisFrame : 1; ///< 이번 프레임에 서비스보다 먼저 읽었다(`sampleGroundOnce`) — 서비스가 내린다
        [[maybe_unused]] uint8 _reserved          : 7;
    };
} // namespace sw
