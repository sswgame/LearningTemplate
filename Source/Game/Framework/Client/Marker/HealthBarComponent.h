#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Color.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Object/Component/Component.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Character/Combat/Health/IHealthListener.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ProgressBarWidget;
    class Widget;
    class WidgetComponent;

    /**
     * @class HealthBarComponent
     * @brief 소유 오브젝트 위에 떠 있는 HP 바입니다.
     * @details 같은 오브젝트의 `WidgetComponent`(Screen 모드의 화면 마커로, 크기, 머리 위 오프셋, 피벗을 가짐)에 막대 위젯을 넣고 값을 채운다.
     *          비율은 셋이다.
     *          - `_targetRatio`: 참 HP 비율이다. 체력 시스템의 알림(`onHealthChanged`, `IHealthListener::broadcast`)이 넣는다.
     *          - `_hpRatio`: 채움 막대의 길이이다. 줄 때는 바로 따라가고(맞은 순간 줄어든다) 늘 때는 `_lerpSpeed` 로 차오른다.
     *          - `_remainRatio`: 피해 흔적이다. 채움보다 길면 `_lerpSpeed` 로 채움까지 줄어들어 "방금 잃은 만큼"을 잠깐 보여 준다.
     *          그림은 겹친 진행 막대 둘이다.
     *          아래 막대는 바탕 색 위에 흔적 색이 `_remainRatio` 까지 차고, 위 막대는 바탕 없이 채움 색이 `_hpRatio` 까지 찬다.
     *          UI 그리기 순서는 위젯 순서라서 겹쳐도 앞뒤가 바뀌지 않는다. 월드 스프라이트처럼 카메라 거리 정렬에 맡기지 않는다.
     *
     *          막대 위젯은 `onBeginPlay` 에서 코드로 만든다. 화면 마커는 한 트리에 모이므로 위젯 이름을 쓰지 않고 자식 순서로 찾는다.
     *          값은 이번 프레임의 틱 뒤에 넣는다. 틱 직후 큐를 쓰는데, 위젯은 게임 스레드만 고칠 수 있기 때문이다.
     *          같은 오브젝트에 `WidgetComponent` 가 없으면 경고를 한 번 남기고 계산만 한다.
     *          막대는 뷰모델 바인딩이 아니라 코드가 값을 넣는다. 화면 마커는 오브젝트마다 하나라서 뷰모델과 문서를 두면 마커 수만큼 생기고,
     *          값은 컴포넌트 필드에 이미 있기 때문이다.
     */
    REFLECT( Category = "UI", DisplayName = "Health Bar Component", Tooltip = "Smooth lerping HP bar drawn by the object's screen-marker WidgetComponent" )
    class SW_GAME_API HealthBarComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;
        REFLECT_INTERFACE( IHealthListener, _healthListenerPort );

        /** @brief 막대 위젯 안의 자식 순서입니다. 겹침 패널의 아래에서 위로 셉니다. */
        static constexpr uint32 kTrailBarIndex = 0;
        static constexpr uint32 kFillBarIndex  = 1;

        HealthBarComponent();
        ~HealthBarComponent() override = default;

        /** @brief 막대 위젯을 같은 오브젝트의 `WidgetComponent` 에 넣고, 비율을 같은 오브젝트의 체력 원천(`IHealthSource`)에 맞춥니다. 원천이 없으면 저장된 `_hpRatio` 를 쓰며 흔적은 없습니다. */
        void onBeginPlay() override;
        /** @brief 채움과 흔적을 참 비율 쪽으로 옮기고, 틱 뒤에 막대 값을 넣게 합니다. */
        void onTick( TickContext& context ) override;
        /** @brief 보임, 색, 비율 필드를 고치면 막대를 다시 채웁니다. 켜고 끄기도 포함합니다. */
        void onPropertyChanged( hashed_string propertyName ) override;
        /** @brief 소유 오브젝트가 꺼지면 막대를 숨깁니다(꺼진 오브젝트는 틱이 돌지 않습니다). */
        void onOwnerActiveInHierarchyChanged() override;
        /**
         * @brief 풀 반환: 시작할 때의 보임으로 돌리고, 비율은 다시 켜진 뒤 첫 틱에 같은 오브젝트의 체력 원천에서 흔적 없이 다시 읽습니다(`onBeginPlay` 와 같은 규칙).
         * @details 되돌리는 순간에는 원천도 아직 되돌리기 전이거나 꺼낸 쪽이 체력을 정하기 전이라, 그 값을 믿지 않고 첫 틱에 읽는다. 원천이 없으면 시작할 때 저장된 칸이다.
         *          시작 전(갓 스폰)이면 바꿀 것이 없습니다.
         */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;
        /**
         * @brief 같은 오브젝트의 체력 시스템이 알린 변화를 받습니다. 다시 두기는 흔적 없이(`resetRatio`) 처리하고, 바뀜은 목표만(`setTargetRatio`) 바꿉니다.
         * @details `_bShowWhenHurt` 면 처음 줄 때 보이고, `_bHideWhenDead` 면 쓰러질 때 숨는다.
         *          둘 다 아니면 쓰러짐도 `_bShowWhenHurt` 에 따라 보인다. 한 방에 쓰러진 적이 그 예이다.
         *          보이기 정책은 바가 정한다. 체력 시스템은 바를 모른다.
         */
        void onHealthChanged( const HealthChangedEvent& event );

        /**
         * @brief 참 HP 비율(0..1)을 넣습니다. 체력 시스템의 입력은 이것 하나입니다. 범위 밖은 묶습니다.
         * @details 줄면 다음 틱에 채움이 바로 줄고 흔적이 남는다. 늘면 채움이 `_lerpSpeed` 로 차오른다.
         *          게임 스레드(틱 밖이나 틱 직후 큐)에서 불러야 한다. 다른 오브젝트의 병렬 틱에서 부르면 이 컴포넌트의 틱과 같은 필드를 쓰게 된다.
         *          데미지는 `deferPostTick` 으로 오므로 보통은 문제가 없다.
         */
        void setTargetRatio( float32 ratio );
        /** @brief 참, 채움, 흔적 셋을 한꺼번에 @p ratio 로 둡니다. 흔적 없이 바로 그 길이가 되며, 스폰과 부활에 씁니다. */
        void resetRatio( float32 ratio );
        /** @brief 참 HP 비율입니다. */
        float32 getTargetRatio() const { return _targetRatio; }
        /** @brief 채움 막대의 비율입니다. */
        float32 getHPRatio() const { return _hpRatio; }
        /** @brief 피해 흔적의 끝 비율입니다(채움보다 짧지 않습니다). */
        float32 getRemainRatio() const { return _remainRatio; }

        /** @brief 바를 보이거나 숨깁니다. 보통 처음 맞을 때 켭니다. */
        void setVisible( bool bVisible );
        /** @brief 바가 보이도록 정해져 있으면 true 입니다. */
        bool isVisible() const { return _bVisible; }

        /** @brief 같은 오브젝트의 화면 마커 컴포넌트를 반환합니다. 없으면 nullptr 입니다. */
        WidgetComponent* findWidgetComponent() const;
        /** @brief 아래(흔적) 막대를 반환합니다. 위젯을 아직 넣지 않았으면 nullptr 이며, 테스트가 값을 읽을 때 씁니다. */
        const ProgressBarWidget* findTrailBar() const { return findBar( kTrailBarIndex ); }
        /** @brief 위(채움) 막대입니다. */
        const ProgressBarWidget* findFillBar() const { return findBar( kFillBarIndex ); }

        /** @brief 막대 위젯(겹침 패널과 진행 막대 둘)을 만듭니다. */
        static unique_ptr<Widget> createBarWidget();

    private:
        /** @brief 시작 비율입니다 — 같은 오브젝트의 체력 원천이 체력을 가지면 그 비율, 아니면 시작할 때 저장된 칸(`_spawnRatio`)입니다. */
        float32 readStartRatio() const;
        /** @brief 틱 직후(트랜스폼 적용 뒤) 게임 스레드에서 막대 값을 넣게 합니다. 틱 밖이면 바로 넣습니다. */
        void scheduleRefresh();
        /** @brief 막대 둘에 비율과 색을 넣고, 숨김이거나 꺼짐이면 마커를 숨깁니다. */
        void refreshWidgets();
        /** @brief 마커 위젯의 막대 @p index(아래에서 위 순서)를 반환합니다. 없으면 nullptr 입니다. */
        ProgressBarWidget* findBar( uint32 index ) const;

    private:
        PROPERTY( Category = "Health", DisplayName = "HP Ratio", Tooltip = "Displayed fill ratio (0..1); drops at once, refills at the lerp speed", Min = 0.0, Max = 1.0,
                  Units = ratio, Meta = "Slider" )
        float32 _hpRatio{ 0.0f };
        PROPERTY( Category = "Health", DisplayName = "Remain Ratio", Tooltip = "Delayed damage trail ratio (0..1)", Min = 0.0, Max = 1.0, Units = ratio, Meta = "Slider" )
        float32 _remainRatio{ 0.0f };
        PROPERTY( Category = "Health", DisplayName = "Target Ratio", Tooltip = "True HP ratio (0..1) set by the health system", Min = 0.0, Max = 1.0,
                  Units = ratio, Meta = "Slider" )
        float32 _targetRatio{ 0.0f };
        PROPERTY( Category = "Animation", DisplayName = "Lerp Speed", Tooltip = "How fast the trail shrinks and the fill refills (per second)", Min = 0.1, Max = 20.0 )
        float32 _lerpSpeed{ 5.0f };
        PROPERTY( Required, Category = "Style", DisplayName = "Fill Color", Tooltip = "Color of the current HP" )
        SRGBColor _fillColor{ 0.0f, 0.0f, 0.0f, 0.0f };
        PROPERTY( Required, Category = "Style", DisplayName = "Trail Color", Tooltip = "Color of the HP just lost" )
        SRGBColor _trailColor{ 0.0f, 0.0f, 0.0f, 0.0f };
        PROPERTY( Required, Category = "Style", DisplayName = "Background Color", Tooltip = "Color of the missing HP" )
        SRGBColor _backgroundColor{ 0.0f, 0.0f, 0.0f, 0.0f };
        PROPERTY( Transient )
        float32 _spawnRatio; ///< 체력 원천이 없을 때 시작한 비율(저장된 칸)
        PROPERTY( Transient )
        uint8 _bSpawnVisible : 1; ///< 시작할 때의 보임(풀 반환이 되돌린다)
        PROPERTY( Category = "Layout", DisplayName = "Visible", Tooltip = "Toggle HP bar visibility" )
        uint8 _bVisible : 1;
        PROPERTY( Category = "Layout", DisplayName = "Show When Hurt", Tooltip = "Show the bar the first time health drops" )
        uint8 _bShowWhenHurt : 1;
        PROPERTY( Category = "Layout", DisplayName = "Hide When Dead", Tooltip = "Hide the bar when the owner dies" )
        uint8 _bHideWhenDead : 1;
        PROPERTY( Transient )
        uint8 _bWarnedNoWidgetComponent : 1; ///< 같은 오브젝트에 WidgetComponent 가 없다고 한 번 알렸다
        PROPERTY( Transient )
        uint8 _bRatioResyncPending : 1; ///< 풀 반환 뒤 첫 틱이 비율을 체력 원천에서 다시 읽는다

    private:
        /** @brief 체력 변화 계약을 주인의 `onHealthChanged` 로 넘기는 포트입니다(`REFLECT_INTERFACE`). */
        struct HealthListenerPort final : IHealthListener
        {
            void onHealthChanged( const HealthChangedEvent& event ) override;
        };
        HealthListenerPort _healthListenerPort;
    };
} // namespace sw
