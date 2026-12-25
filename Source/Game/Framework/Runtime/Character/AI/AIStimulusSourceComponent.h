/**
 * @file AIStimulusSourceComponent.h
 * @brief AI 감각에 닿는 자극 원천입니다. 등록하면 팀 · 자극 종류로 나눈 씬 공간 색인(`SceneSpatialGridSubsystem` 층)에 오르고, 감각(`AIPerception::sense` 씬 판)이 그 색인을 직접 묻습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/SlotHandle.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Character/AI/AIPerception.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    struct SpatialGridLayerDesc;

    /**
     * @class AIStimulusSourceComponent
     * @brief 언리얼 `UAIPerceptionStimuliSourceComponent` 에 해당합니다. 게임이 후보 목록을 골라 넘기지 않고, 원천이 등록 · 해제할 때만 색인에 오르내립니다.
     * @details 자리는 색인이 월드 변경 번호로 따라간다(`SceneSpatialGridSubsystem` — 원천은 틱하지 않는다). 감각은 자기 팀이 아닌 층만 묻는다.
     *          소리는 `reportNoise` 가 반경을 걸고 `clearNoise` 가 거둔다(틱 안이면 색인 고치기를 틱 뒤로 미룬다).
     */
    REFLECT( Category = "AI", DisplayName = "AI Stimulus Source", Tooltip = "Registers this object in the AI perception index (by team and stimulus kind) so AI senses find it without a candidate list" )
    class SW_GAME_API AIStimulusSourceComponent : public Component
    {
    public:
        REFLECT_BODY();

        /** @brief 색인이 나누는 팀 수입니다. 팀 번호는 0 .. kTeamCount - 1 입니다. */
        static constexpr uint8 kTeamCount = 4;
        /** @brief 층마다 처음 거는 셀 크기(m)입니다. 소리 반경이 크면 색인이 셀을 키운다. */
        static constexpr float32 kCellSize = 8.0f;

        explicit AIStimulusSourceComponent( GameObject& owner );
        ~AIStimulusSourceComponent() override = default;

        uint8 getTeam() const { return _team; }
        /** @brief 팀을 정합니다. 등록된 뒤에 바꾸면 색인의 층도 옮깁니다(길들이기 — 틱 안이면 틱 뒤에 옮긴다). */
        void setTeam( uint8 team );
        bool isVisible() const { return _bVisible; }
        /** @brief 소리를 냅니다. 반경 안의 다른 팀 감각이 듣습니다. 다시 부르면 반경을 바꾸고, `clearNoise` 까지 남습니다. */
        void reportNoise( float32 radius );
        /** @brief 소리를 거둡니다. 틱 안에서 부르면 틱 뒤 큐에서 거두므로, 그 큐에 먼저 선 감각(프레임 시스템)은 이번 프레임까지 듣습니다. */
        void clearNoise();
        /** @brief 지금 내는 소리의 반경(m)입니다. 0 이면 조용합니다. */
        float32 getNoiseRadius() const { return _noiseRadius; }

        /** @brief 팀 @p team 의 @p kind 층입니다. 범위 밖 팀은 단언으로 멈춥니다. */
        static const SpatialGridLayerDesc& getLayer( uint8 team, AIStimulusKind kind );
        /**
         * @brief @p ownTeam 이 아닌 팀의 원천 중 @p eye 둘레 반 크기 @p range 상자에 걸린 것(보이는 몸 · 상자에 닿는 소리)을 @p outListStimulus 에 담습니다(먼저 비운다).
         * @details 종류마다 하나씩 담는다(번호 = 오브젝트 id — 보이면서 소리를 내면 둘). 고르기만 하고 보이는지 · 들리는지는 감각이 지금 자리로 판정한다.
         *          @p hearingScale 이 1 보다 크면(밝은 귀) 소리는 반경 × 배율까지 고른다.
         *          @p inoutListKey 는 질의 버퍼다(감각이 들고 있어 프레임마다 새로 잡지 않는다).
         */
        static void collectStimuli( const GameObjectManager& manager, uint8 ownTeam, const float3& eye, float32 range, float32 hearingScale, vector<AIStimulus>& outListStimulus, vector<Component*>& inoutListKey );

        void onPostLoad() override;

    protected:
        void onPropertyChanged( PropertyName propertyName ) override;
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        /** @brief 지금 팀의 시야 · 청각 층에 오릅니다. 씬 컴포넌트가 없거나 팀이 범위 밖이면 오르지 않습니다. */
        void addToIndex( GameObjectManager& manager );
        void removeFromIndex( GameObjectManager& manager );
        /** @brief 지금 팀 · 보임으로 색인의 층을 다시 고릅니다. 등록하지 않았으면 할 일이 없고, 틱 안이면 틱 뒤에 합니다. */
        void refreshIndex();
        /** @brief 청각 층 항목의 반 크기를 지금 소리 반경으로 맞춥니다(틱 안이면 틱 뒤에). */
        void applyHearingExtent();

    private:
        PROPERTY( Category = "AI", DisplayName = "Team", Min = 0, Max = 3, Tooltip = "Team index; AI senses only look at teams other than their own" )
        uint8 _team{ 0 };
        PROPERTY( Category = "AI", DisplayName = "Visible", Tooltip = "Registers the body for sight; turn off for sources that are only heard" )
        uint8 _bVisible : 1;
        PROPERTY( Transient )
        uint8 _bClearPending : 1; ///< 미룬 거두기가 아직 유효한지

        PROPERTY( Transient )
        float32 _noiseRadius;
        PROPERTY( Transient )
        SlotHandle _arrEntry[kEnumCount<AIStimulusKind>];
    };
} // namespace sw
