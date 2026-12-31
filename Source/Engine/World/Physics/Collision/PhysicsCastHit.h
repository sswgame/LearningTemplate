/**
 * @file PhysicsCastHit.h
 * @brief 레이캐스트, 셰이프 캐스트, 겹침 질의의 필터 조건과 결과입니다. 2D 와 3D 가 같은 템플릿을 씁니다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Physics/PhysicsBodyDesc.h"

#include <limits>

namespace sw
{
    /**
     * @class PhysicsLayerMask
     * @brief 물리 질의가 볼 레이어의 집합입니다(비트 n = 레이어 n). 기본값이 없고 정수에서 저절로 바뀌지 않아, 질의를 쓰는 쪽이 볼 층을 반드시 고른다.
     * @details 유니티의 `layerMask` 는 빠뜨릴 수 있는 인자라 빠뜨리면 모든 층을 본다 — 땅 · 지붕을 찾는 광선이 캐릭터 몸을 맞히는 결함이 거기서 나온다. 언리얼의 채널 질의
     *          (`LineTraceByChannel`)처럼 필수로 둔다. 땅은 `ScenePhysicsSubsystem::getGroundQueryLayerMask`, 트레이스 채널은 `ScenePhysicsSubsystem::makeTraceFilter`,
     *          프로필 하나는 `PhysicsSettings::findLayerMask` 가 준다.
     */
    class PhysicsLayerMask
    {
    public:
        /** @brief 아무 층도 보지 않습니다(층을 모으는 시작 값). */
        static constexpr PhysicsLayerMask makeEmpty() { return PhysicsLayerMask{ 0u }; }
        /** @brief 모든 층입니다. 캐릭터 · 래그돌 · 파편도 맞으니 땅 · 지붕을 찾는 질의에는 쓰지 않습니다. */
        static constexpr PhysicsLayerMask makeAll() { return PhysicsLayerMask{ ~0u }; }
        /** @brief 데이터가 든 비트를 그대로 옮깁니다(VFX 충돌 층 · 응답 표의 행). */
        static constexpr PhysicsLayerMask makeFromBits( uint32 bits ) { return PhysicsLayerMask{ bits }; }
        /** @brief 레이어 하나입니다. 마스크 폭 밖 번호는 아무 층도 아닙니다. */
        static constexpr PhysicsLayerMask makeLayer( uint8 layer ) { return PhysicsLayerMask{ layer < std::numeric_limits<uint32>::digits ? 1u << layer : 0u }; }

        /** @brief 레이어가 들어 있으면 true 입니다. 마스크 폭 밖 번호는 false 입니다. */
        constexpr bool contains( uint8 layer ) const { return ( _bits & makeLayer( layer )._bits ) != 0; }
        /** @brief 볼 층이 하나도 없으면 true 입니다. */
        constexpr bool isEmpty() const { return _bits == 0; }
        /** @brief 비트입니다(비트 n = 레이어 n). */
        constexpr uint32 getBits() const { return _bits; }

        constexpr PhysicsLayerMask operator|( PhysicsLayerMask other ) const { return PhysicsLayerMask{ _bits | other._bits }; }
        constexpr bool             operator==( PhysicsLayerMask other ) const { return _bits == other._bits; }

    private:
        explicit constexpr PhysicsLayerMask( uint32 bits )
            : _bits{ bits }
        {
        }

    private:
        uint32 _bits{ 0 }; ///< 값은 늘 생성자가 준다. 초기값이 없으면 clang-tidy 가 기본 생성되는 형식으로 읽어, 이것을 담는 구조체마다 초기화하지 않았다고 알린다
    };

    /**
     * @brief 질의가 무엇을 볼지 정합니다. 볼 층은 만들 때 반드시 적고(`PhysicsQueryFilter{ 층 }` — 빈 필터는 컴파일되지 않는다), 트리거는 켜야 봅니다.
     * @details 레이어 테이블(`PhysicsSettings`)은 바디끼리의 충돌만 정한다. 질의는 이 마스크만 본다.
     */
    struct PhysicsQueryFilter
    {
        PhysicsLayerMask  _layerMask;    ///< 볼 층. 기본값이 없다(`PhysicsLayerMask`)
        PhysicsBodyHandle _ignoreBody{}; ///< 이 바디는 보지 않는다(쏘는 쪽 자신).
        bool              _bIncludeTriggers{ SW_FALSE };
        uint64            _ignoreUserData{ 0 }; ///< 0 이 아니면 사용자 값이 이것인 바디는 모두 보지 않는다(쏘는 오브젝트의 래그돌 뼈와 무기 전부).
    };

    /** @brief 레이나 셰이프 캐스트가 처음 닿은 지점입니다. */
    template <typename TDimension>
    struct PhysicsCastHit
    {
        using Vector = typename TDimension::Vector;

        PhysicsBodyHandle _body{};
        uint64            _userData{ 0 };
        Vector            _point{};          ///< 닿은 점이다(월드).
        Vector            _normal{};         ///< 닿은 면의 법선이다(월드, 쏜 쪽을 향한다).
        float32           _fraction{ 0.0f }; ///< 쏜 길이에 대한 비율이다(0..1).
        float32           _distance{ 0.0f }; ///< 출발점에서 닿은 지점까지의 거리다(미터).
        hashed_string     _material{};       ///< 닿은 셰이프의 물리 재질 이름이다(발소리와 탄흔에 쓰며, 레이캐스트만 채운다).

        /**
         * @brief 여러 닿음을 모으는 질의(`raycastAll`, `shapeCastAll`)의 결과 @p inoutListHit 의 @p firstIndex 부터 끝까지를 바디마다 가장 가까운 닿음 하나만 남기고
         *        가까운 순서로 정렬합니다. 두 백엔드가 같은 모양의 결과를 낸다. 남은 수를 돌려줍니다.
         * @details 컴파운드 바디는 서브 셰이프마다 따로 잡히므로 바디 하나가 여러 번 나온다. 거리가 같으면 바디 핸들 순서로 정해 결과가 결정적이다.
         *          출력 끝에서 제자리로 처리하므로 임시 버퍼를 할당하지 않는다.
         */
        static uint32 keepNearestPerBody( vector<PhysicsCastHit>& inoutListHit, size_t firstIndex )
        {
            // 시작 반복자는 erase 뒤 무효라 쓸 때마다 번호에서 다시 잡는다.
            const auto first = [&inoutListHit, firstIndex]
            { return inoutListHit.begin() + static_cast<ptrdiff_t>( firstIndex ); };
            VectorUtil::sortRange( first(), inoutListHit.end(), []( const PhysicsCastHit& lhs, const PhysicsCastHit& rhs )
            { return lhs._body == rhs._body ? lhs._fraction < rhs._fraction : lhs._body < rhs._body; } );
            inoutListHit.erase( std::unique( first(), inoutListHit.end(), []( const PhysicsCastHit& lhs, const PhysicsCastHit& rhs )
            { return lhs._body == rhs._body; } ),
                                inoutListHit.end() );
            VectorUtil::sortRange( first(), inoutListHit.end(), []( const PhysicsCastHit& lhs, const PhysicsCastHit& rhs )
            { return lhs._fraction == rhs._fraction ? lhs._body < rhs._body : lhs._fraction < rhs._fraction; } );
            return static_cast<uint32>( inoutListHit.size() - firstIndex );
        }
    };

    using PhysicsCastHit3D = PhysicsCastHit<PhysicsDimension3D>;
    using PhysicsCastHit2D = PhysicsCastHit<PhysicsDimension2D>;

    /** @brief 일괄 광선 질의(`IPhysicsScene3D::raycastSegments`)의 선분 하나입니다(월드). */
    struct PhysicsSegment3D
    {
        float3 _from{};
        float3 _to{};
    };

    /** @brief 일괄 광선 질의에서 무엇인가에 닿은 선분 하나의 결과입니다. */
    struct PhysicsSegmentHit3D
    {
        uint32           _segmentIndex{ 0 }; ///< 질의에 넘긴 목록에서의 번호
        PhysicsCastHit3D _hit{};
    };
} // namespace sw
