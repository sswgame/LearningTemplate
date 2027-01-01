/**
 * @file KillcamComponent.h
 * @brief 킬캠 — 판정이 끝낸 발을 고정 용량으로 기록하고, 고른 발을 그 오브젝트의 카메라로 연출 재생합니다(탄 따라가기 → 명중 클로즈업 → 게임 카메라로 돌아감).
 * @details 연출 전용 재생이다: 기록(`KillcamShot`)만 읽고 피해 · 물리 · 입력 · 네트워크를 다시 돌리지 않는다. 화면은 엔진 카메라 레지스트리의 컷 카메라(`CameraRegistry::setCutCamera`)로 덮고,
 *          끝나거나 건너뛰면(`skip`) 푼다 — 시퀀서 카메라 컷과 같은 길이라 게임 카메라가 원래 규칙으로 돌아간다. 길이는 설정의 상한에서 자른다(`KillcamSettings::_max`).
 *          서버 권위 게임은 서버가 정한 명중을 받아 `recordShot` 에 넣고, 관전 · 재접속은 기록이 고정 용량이라 마지막 몇 발만 남는다(오래된 발은 덮인다).
 *          배치: 씬에 카메라(`CameraComponent`, 역할 Custom)와 이 컴포넌트를 단 오브젝트 하나 — 카메라가 없으면 재생은 오류로 멈춘다.
 *          명중에서 멈춘 동안에는 맞은 몸을 뼈대로 보인다(스나이퍼 엘리트의 X선 킬캠). 잔혹 표현을 끄면(`gv_gore`) 하지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"
#include "Game/Samples/Hub/Shooter3D/KillcamShot.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /** @brief 맞은 부위(히트 존) 하나에 겹쳐 보이는 장기입니다. */
    REFLECT()
    struct KillcamOrgan
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Hit zone of the physics asset" )
        hashed_string _zone{};
        PROPERTY( Min = 0.01, Units = m, Tooltip = "Radius of the organ drawn at the hit", Meta = "Shape=None" )
        float32 _radius{ 0.1f };
        PROPERTY( ColorHDR, Tooltip = "Colour of the organ (linear HDR)" )
        float4 _color{ 6.0f, 0.4f, 0.4f, 1.0f };
    };

    /**
     * @class KillcamComponent
     * @brief 킬캠 기록과 연출 재생입니다. 파일 머리말 참고.
     * @details X선 연출은 멈춤 구간마다 맞은 몸의 메시를 숨기고 기록한 뼈대(`KillcamHit::_listBoneSegment`)와 장기를 게임 모드(`_gameMode`)의 트레이서 · 이펙트 풀로 그린다.
     *          판정 결과를 다시 셈하지 않는다 — 뼈대는 쓰러뜨린 순간에 기록한 값이고, 탄이 지난 길 가까운 뼈가 부서진 색이다.
     */
    REFLECT( Category = "Combat", DisplayName = "Killcam", Tooltip = "Records resolved shots and replays one through this object's camera (bullet follow, hit close-ups, skeleton view while it holds on a hit)" )
    class KillcamComponent : public GameComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( KillcamComponent );

        explicit KillcamComponent( GameObject& owner );
        ~KillcamComponent() override = default;

        void onEndPlay() override;
        /** @brief 기록과 재생 중인 발의 자리를 옮깁니다. */
        void onWorldOriginShifted( const float3& delta ) override;
        void onTick( TickContext& context ) override;

        /** @brief 판정이 끝낸 발 하나를 기록합니다. 가득 차면 가장 오래된 발을 덮는다. */
        void recordShot( const KillcamShot& shot );
        /** @brief 쓰러뜨린 발 가운데 가장 최근 것을 재생합니다. 없거나 카메라가 없으면(오류) false 입니다. */
        bool playLastKill();
        /** @brief 기록 @p shot 을 재생합니다. 오브젝트에 카메라가 없으면 오류를 남기고 false 입니다. */
        bool play( const KillcamShot& shot );
        /** @brief 재생을 끝내고 게임 카메라를 돌려줍니다(건너뛰기). */
        void skip();

        FUNCTION( Watch = "Killcam.Playing", Tooltip = "1 while the first killcam replays a shot" )
        bool                   isPlaying() const { return _bPlaying == SW_TRUE; }
        const KillcamSettings& getSettings() const { return _settings; }
        /** @brief 이 순간의 자세입니다(재생 중이 아니면 마지막 값). */
        const KillcamPose& getPose() const { return _pose; }

        /** @brief 씬의 킬캠(씬에 하나, 쏘는 쪽이 기록을 넣을 곳)입니다. 없으면 nullptr 입니다. 킬캠이 없는 씬은 기록하지 않는다. 둘 이상이면 오류를 남기고 nullptr 이다(어느 쪽에 기록할지 등록 순서로 고르지 않는다). 레지스트리를 읽어 씬을 훑지 않는다. */
        static KillcamComponent* findInScene( const GameObjectManager& manager );

    private:
        /** @brief 지금 순간의 카메라를 오브젝트에 놓습니다. */
        void applyPose();
        /** @brief 보여야 하는 명중(멈춘 명중)이 바뀌었으면 X선 연출을 다시 맞추게 합니다(틱 뒤 `flushXray`). */
        void updateXray( TickContext& context );
        /** @brief 앞 X선 연출을 걷고 멈춘 명중을 그립니다. 게임 스레드, 틱 밖. */
        void flushXray();
        void showXray( GameObjectManager& manager, const KillcamHit& hit );
        /** @brief 숨긴 몸을 다시 보입니다. */
        void hideXray( GameObjectManager& manager );

        /** @brief 탄이 지난 길(@p entry → @p exit)에서 @p radius 안의 뼈(두 점 @p from · @p to)가 부서진 것으로 보이는지입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool isBroken( const float3& entry, const float3& exit, const float3& from, const float3& to, float32 radius )
        {
            return float3::getDistanceSquaredBetweenSegments( entry, exit, from, to ) <= radius * radius;
        }

    private:
        PROPERTY( Category = "Killcam", DisplayName = "Settings", Tooltip = "Follow speed, distances, hold and the longest killcam" )
        KillcamSettings _settings{};
        PROPERTY( Category = "Killcam", DisplayName = "Shot Capacity", Min = 1, Max = 64, Tooltip = "Recent shots kept; older shots are overwritten" )
        uint32 _shotCapacity{ 8 };
        PROPERTY( NoSave )
        int32 _brokenCount; ///< 그 가운데 부서진 색인 뼈 수
        PROPERTY( Category = "X-Ray", DisplayName = "Organs", Tooltip = "Organ drawn at a hit in a zone (zones without one show bones only)" )
        vector<KillcamOrgan> _listOrgan{};
        PROPERTY( ColorHDR, Category = "X-Ray", DisplayName = "Bone Colour", Tooltip = "Linear HDR colour of the bones" )
        float4 _boneColor{ 2.5f, 2.8f, 3.0f, 1.0f };
        PROPERTY( ColorHDR, Category = "X-Ray", DisplayName = "Broken Colour", Tooltip = "Linear HDR colour of the bones the bullet broke" )
        float4 _brokenColor{ 8.0f, 1.0f, 0.2f, 1.0f };
        PROPERTY( Category = "X-Ray", DisplayName = "Bone Width", Min = 0.001, Units = m, Tooltip = "Thickness of a drawn bone" )
        float32 _boneWidth{ 0.03f };
        PROPERTY( Category = "X-Ray", DisplayName = "Break Radius", Min = 0.0, Units = m, Tooltip = "Bones this close to the bullet path are shown broken", Meta = "Shape=None" )
        float32 _breakRadius{ 0.25f };
        PROPERTY( Category = "X-Ray", DisplayName = "Break Depth", Min = 0.0, Units = m, Tooltip = "How far past the entry point the bullet path breaks bones" )
        float32 _breakDepth{ 1.5f }; ///< 맞은 자리는 히트박스 겉면이다. 큰 몸(QuadShell 몸 상자 0.9 ~ 1.3 m)의 뼈는 안쪽에 있다

        // 아래 연출 상태는 `RuntimeState` 가 아니다 — 킬캠 연출은 리플레이에 실리지 않는 명령 · 사용자 설정(`gv_gore`)을 따라 달라져, 해시에 접으면 재생이 갈린다.
        /** @brief 보일 명중이 없다는 `_wantedHit` 값입니다. */
        static constexpr int32 kNoHit = -1;

        PROPERTY( NoSave )
        uint8                  _bPlaying : 1;
        [[maybe_unused]] uint8 _reserved : 7;
        PROPERTY( NoSave )
        vector<KillcamShot> _listShot; ///< 기록(가장 오래된 것이 앞)
        PROPERTY( NoSave )
        KillcamShot _playing; ///< 재생 중인 발(사본 — 기록이 덮여도 끝까지 간다)
        PROPERTY( NoSave )
        KillcamPose _pose; ///< 지금 순간
        PROPERTY( NoSave )
        float32 _elapsed; ///< 재생한 시간(초)
        PROPERTY( NoSave )
        int32 _wantedHit; ///< X선으로 보여야 하는 명중 번호
        PROPERTY( NoSave )
        int32 _boneCount; ///< 지금 보이는 뼈 수
        PROPERTY( NoSave )
        GameObjectHandle _hiddenBody; ///< X선 동안 메시를 숨긴 몸
        Subscription     _cameraCut;  ///< 재생 동안 쥔 컷 자리(`CameraRegistry::setCutCamera`)
    };
} // namespace sw
