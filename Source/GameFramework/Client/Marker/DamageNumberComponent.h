#pragma once
#include "Core/Container/string.h"
#include "Core/Foundation/Duration.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/Color.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Reflection/ReflectionMacros.h"

#include "GameFramework/GameFrameworkExports.h"

namespace sw
{
    class GameObjectManager;
    class TextWidget;
    class WidgetComponent;

    /**
     * @class DamageNumberComponent
     * @brief 소유 오브젝트 위치에 데미지 숫자를 띄웁니다. 위로 떠오르며 흐려지고, 수명이 다하면 오브젝트를 지웁니다.
     * @details 숫자는 같은 오브젝트의 `WidgetComponent`(Screen 모드의 화면 마커)에 넣는 글 위젯 하나이다.
     *          스타일 클래스는 `damage` 이며 테마 시트가 크기, 굵기, 외곽선을 정한다. 색은 `_color` 이고, 불투명도는 `_alpha` 이며 수명에 따라 1 에서 0 으로 줄어든다.
     *          화면 공간이라 거리와 상관없이 같은 크기로 선명하다.
     *          값, 색, 알파는 틱 뒤에 넣는다. 위젯은 게임 스레드만 고칠 수 있기 때문이다.
     *          피해를 내는 곳은 `spawnNumber` 하나만 쓴다. 마커와 숫자 컴포넌트를 함께 붙여 준다.
     */
    REFLECT( Category = "UI", DisplayName = "Damage Number Component", Tooltip = "Floating damage number drawn by the object's screen-marker WidgetComponent" )
    class SW_GF_API DamageNumberComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        /** @brief 숫자 글 위젯의 스타일 클래스입니다. 엔진 기본 테마의 `TextWidget.damage` 입니다. */
        static constexpr const utf8* kStyleClass = "damage";

        DamageNumberComponent();
        ~DamageNumberComponent() override = default;

        /**
         * @brief 글 위젯을 같은 오브젝트의 `WidgetComponent` 에 넣고, 알파를 흐른 수명에서 구합니다.
         * @details 흐른 수명(`_currentLife`)은 되돌리지 않는다. 떠 있는 동안 상태를 다시 읽은 숫자(플레이 중 되돌리기, 핫 리로드)는 남은 수명을 이어 간다.
         *          새로 만든 숫자는 0 에서 시작한다.
         */
        void onBeginPlay() override;
        /** @brief 떠오르고 흐려지며, 수명이 다하면 오브젝트를 지웁니다. 틱 뒤에 글 위젯 값을 넣게 합니다. */
        void onTick( TickContext& context ) override;
        /** @brief 값이나 색 필드를 고치면 글 위젯을 다시 채웁니다. */
        void onPropertyChanged( hashed_string propertyName ) override;
        /** @brief 소유 오브젝트가 꺼지면 숫자를 숨깁니다. */
        void onOwnerActiveInHierarchyChanged() override;

        /** @brief 보일 값을 정합니다. 데미지 이벤트의 입력이며, 음수면 '-' 가 붙습니다. 시작 전이면 시작할 때 그립니다. */
        void setDamageValue( int32 value );
        /** @brief 보일 값입니다. */
        int32 getDamageValue() const { return _damageValue; }
        /** @brief 글자 색(알파 포함)을 정합니다. 그리는 불투명도는 이 알파에 `getAlpha()` 를 곱한 값입니다. */
        void setColor( const SRGBColor& color );
        /** @brief 글자 색입니다. */
        const SRGBColor& getColor() const { return _color; }
        /** @brief 지금 흐림 정도입니다. 1 에서 0 으로 줄어듭니다. */
        float32 getAlpha() const { return _alpha; }
        /** @brief 사라지기까지의 시간입니다. 0 이면 지우지 않고 그대로 두며, 씬에 놓은 견본 숫자가 그렇습니다. */
        void     setLifeTime( Duration lifeTime ) { _lifeTimeSeconds = lifeTime < Duration::zero() ? Duration::zero() : lifeTime; }
        Duration getLifeTime() const { return _lifeTimeSeconds; }
        /** @brief 위로 떠오르는 빠르기(m/s)입니다. 수명이 0 이면 움직이지 않습니다. */
        void    setFloatSpeed( float32 floatSpeed ) { _floatSpeed = floatSpeed; }
        float32 getFloatSpeed() const { return _floatSpeed; }

        /**
         * @brief 피해 숫자 하나를 @p position 에 띄웁니다. 떠오르며 흐려지다가 수명이 다하면 지워집니다.
         * @details 피해를 내는 곳(`AbilitySystemComponent` — 체력을 쥐는 유일한 컴포넌트)이 이것 하나를 쓴다.
         *          오브젝트에 씬 컴포넌트, 화면 마커(`WidgetComponent`, 가운데 피벗), 이 컴포넌트를 붙인다.
         *          틱 중이면 만들기를 틱 직후로 미룬다. 틱 안에서는 컴포넌트를 붙일 수 없기 때문이다.
         *          수명 · 빠르기 · 색은 컴포넌트 칸의 기본값이다 — 게임은 gamesettings `<Defaults>` 로 바꾼다(언리얼 클래스 기본값 자리).
         */
        static void spawnNumber( const GameObjectManager& manager, const float3& position, int32 value );

        /** @brief 같은 오브젝트의 화면 마커 컴포넌트를 반환합니다. 없으면 nullptr 입니다. */
        WidgetComponent* findWidgetComponent() const;
        /** @brief 숫자 글 위젯을 반환합니다. 아직 넣지 않았으면 nullptr 이며, 테스트가 글, 색, 불투명도를 읽을 때 씁니다. */
        const TextWidget* findTextWidget() const;

    private:
        /** @brief 흐른 수명에 맞는 흐림(1 에서 0)입니다. 수명이 0 이면(사라지지 않는 숫자) 1 입니다. */
        float32 computeAlpha() const;
        /** @brief 틱 직후(트랜스폼 적용 뒤) 게임 스레드에서 글 위젯 값을 넣게 합니다. 틱 밖이면 바로 넣습니다. */
        void scheduleRefresh();
        /** @brief 글 위젯에 값, 색, 불투명도를 넣고, 꺼졌으면 마커를 숨깁니다. */
        void refreshWidget();

    private:
        PROPERTY( Category = "Damage", DisplayName = "Damage Value", Tooltip = "Number to show" )
        int32 _damageValue{ 0 };
        PROPERTY( Category = "Animation", DisplayName = "Life Time", Tooltip = "Seconds until the number fades out and the object is destroyed; 0 keeps it", Min = 0.0 )
        Duration _lifeTimeSeconds{ Duration::fromMilliseconds( 900 ) };
        PROPERTY( Category = "Animation", DisplayName = "Current Life", Tooltip = "Seconds since the number appeared", ReadOnly, Units = s )
        float32 _currentLife{ 0.0f };
        PROPERTY( Category = "Animation", DisplayName = "Float Speed", Tooltip = "Upward speed in world units per second", Units = "m/s" )
        float32 _floatSpeed{ 1.2f };
        PROPERTY( Category = "Animation", DisplayName = "Alpha", Tooltip = "Current fade (1 to 0)", Min = 0.0, Max = 1.0, ReadOnly )
        float32 _alpha{ 0.0f };
        PROPERTY( Category = "Style", DisplayName = "Color", Tooltip = "Text color; alpha is multiplied by the fade" )
        SRGBColor          _color{ 1.0f, 0.85f, 0.25f, 1.0f };
        SW_TRANSIENT uint8 _bWarnedNoWidgetComponent : 1; ///< 같은 오브젝트에 WidgetComponent 가 없다고 한 번 알렸다
    };
} // namespace sw
