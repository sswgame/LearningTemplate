/**
 * @file CoasterTrack.h
 * @brief 롤러코스터 트랙을 구현합니다. 조각(스테이션, 리프트, 낙하, 언덕, 회전, 루프, 브레이크, 부스터)을 이어 만들고 거리로 샘플하는 곡선입니다.
 *
 * @details 좌표계는 엔진과 같다. +Y 가 위이고, 요 0 이 +Z 앞이며, 오른쪽은 `up.cross( forward )` 이다. 모든 조각은 수평으로 들어와 수평으로 나간다
 *          (기울기가 조각 경계에서 이어진다). 그래서 조각을 아무 순서로 이어도 곡선이 꺾이지 않고, 마지막에 `closeCircuit` 이 끝에서 시작으로
 *          에르미트 곡선을 이어 회로를 닫는다. 롤러코스터 타이쿤처럼 "조각을 이어 붙이는" 방식으로 만든다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class XMLNode;
    struct CoasterPhysicsParams;
    struct CoasterRatingWeights;

    // ------------------------------------------------------------------------------
    // 1) 조각과 구간 표시
    // ------------------------------------------------------------------------------
    /** @brief 트랙 조각의 종류입니다. 데이터(XML)에는 열거자 이름 그대로 적습니다(철자 그대로 — `ENUM()` 이름). 값은 `CoasterPieceShape` 의 칸 차례(도는 방향, 높이 방향, 언덕, 루프, 구간 표시)입니다. */
    ENUM( Data = "CoasterPieceShape" )
    enum class CoasterPieceType : uint8
    {
        Station   ENUMERATOR( Data = { 0.0f, 0.0f, false, false, CoasterSegmentFlag::Station } ) = 0, ///< 수평 직선에 스테이션 표시가 붙는다(열차를 정해진 속도로 맞춘다)
        Straight  ENUMERATOR( Data = { 0.0f, 0.0f, false, false, CoasterSegmentFlag::None } ),        ///< 수평 직선
        LiftHill  ENUMERATOR( Data = { 0.0f, 1.0f, false, false, CoasterSegmentFlag::Lift } ),        ///< 체인 리프트로 올라간다(`_height` 만큼 올라가고 수평 길이는 `_length`)
        Drop      ENUMERATOR( Data = { 0.0f, -1.0f, false, false, CoasterSegmentFlag::None } ),       ///< 내려간다(`_height` 만큼 내려가고 수평 길이는 `_length`)
        Hill      ENUMERATOR( Data = { 0.0f, 0.0f, true, false, CoasterSegmentFlag::None } ),         ///< 올라갔다 내려오는 낙타 등 언덕이다(`_height`). 빠르면 에어타임이 생긴다
        TurnLeft  ENUMERATOR( Data = { -1.0f, 0.0f, false, false, CoasterSegmentFlag::None } ),       ///< 왼쪽으로 `_angle` 도, 반지름 `_radius`, 뱅크 `_bank` 도, 높이 변화 `_height`(헬릭스)로 돈다
        TurnRight ENUMERATOR( Data = { 1.0f, 0.0f, false, false, CoasterSegmentFlag::None } ),        ///< 오른쪽으로 돌며, 나머지는 TurnLeft 와 같다
        Loop      ENUMERATOR( Data = { 0.0f, 0.0f, false, true, CoasterSegmentFlag::None } ),         ///< 수직 클로소이드 루프이다(높이 2 x `_radius`, 아래는 1.4R, 위는 0.6R). 끝이 옆으로 `_width` 만큼 비켜 나가서 자기 자신과 겹치지 않는다
        Brakes    ENUMERATOR( Data = { 0.0f, 0.0f, false, false, CoasterSegmentFlag::Brake } ),       ///< 수평 직선에 브레이크가 붙는다(그 속도 위이면 감속한다)
        Booster   ENUMERATOR( Data = { 0.0f, 0.0f, false, false, CoasterSegmentFlag::Booster } ),     ///< 수평 직선에 부스터가 붙는다(그 속도 아래이면 가속한다)
        Count,
    };

    /** @brief 트랙 점 하나에 붙는 구간 표시(비트)입니다. 열차 물리가 읽습니다. */
    ENUM( Flags )
    enum class CoasterSegmentFlag : uint8
    {
        None    = 0,
        Station = 1u << 0,
        Lift    = 1u << 1,
        Brake   = 1u << 2,
        Booster = 1u << 3
    };

    /** @brief 조각 종류마다의 모양입니다. 방향 · 높이 부호가 0 이 아니거나 깃발이 서면 그 모양이고, 모두 아니면 수평 직선입니다. */
    struct CoasterPieceShape
    {
        float32            _turnSign; ///< 수평으로 도는 방향(-1 왼쪽, +1 오른쪽)
        float32            _riseSign; ///< 끝 높이가 `_height` 만큼 바뀌는 방향(+1 오름, -1 내림)
        bool               _bHill;    ///< 올라갔다 제 높이로 내려온다
        bool               _bLoop;    ///< 수직 루프
        CoasterSegmentFlag _flags;    ///< 점에 붙는 구간 표시
    };

    /** @brief 조각 하나입니다. 종류마다 쓰는 값이 다르며, 쓰지 않는 값은 무시합니다. `<Piece>` 의 스키마이기도 합니다. */
    REFLECT()
    struct CoasterTrackPiece
    {
        REFLECT_BODY();

        PROPERTY( Required )
        CoasterPieceType _type{ CoasterPieceType::Straight };
        PROPERTY( Min = 0.1 )
        float32 _length{ 10.0f }; ///< 수평 길이(m)이다. Station, Straight, LiftHill, Drop, Hill, Brakes, Booster 가 쓴다
        PROPERTY()
        float32 _height{ 0.0f }; ///< 높이 변화(m)이다. LiftHill 은 +, Drop 은 양수로 적으면 내려가고, Hill 은 꼭대기 높이, Turn 은 헬릭스이며 부호를 그대로 따른다
        PROPERTY( Min = 1.0 )
        float32 _radius{ 10.0f }; ///< 반지름(m)이다. Turn 이 쓰며, Loop 는 높이의 절반이다
        PROPERTY( Min = 1.0, Max = 360.0 )
        Radians _angle{ Radians::fromDegrees( 90.0f ) }; ///< 회전각이다(데이터 · 범위는 도). Turn 이 쓴다
        PROPERTY()
        Radians _bank{}; ///< 뱅크이다(데이터는 도). 회전 안쪽으로 기울며 Turn 이 쓴다
        PROPERTY( Min = 0.0 )
        float32 _width{ 3.0f }; ///< 옆 비킴(m)이다. Loop 가 쓴다
    };

    // ------------------------------------------------------------------------------
    // 2) 트랙: 샘플 점 목록과 거리 매개변수
    // ------------------------------------------------------------------------------
    /** @brief 트랙 위 한 지점의 좌표계입니다(탑승자 기준이며, 앞, 위, 오른쪽은 서로 직교하는 단위 벡터입니다). */
    struct CoasterTrackFrame
    {
        float3             _position{};
        float3             _forward{ 0.0f, 0.0f, 1.0f };
        float3             _up{ 0.0f, 1.0f, 0.0f };
        float3             _right{ 1.0f, 0.0f, 0.0f };
        CoasterSegmentFlag _flags{ CoasterSegmentFlag::None };
    };

    /**
     * @class CoasterTrack
     * @brief 일정 간격(약 0.25 m)으로 샘플한 트랙 곡선입니다. 거리 `s`(m)로 위치와 좌표계를 묻습니다.
     * @details 회로가 닫혀 있으면(`isClosed`) 거리는 한 바퀴 길이로 감긴다(음수도 마찬가지이다). 열려 있으면 양 끝에서 잘린다.
     */
    class SW_KIT_API CoasterTrack
    {
    public:
        /** @brief 샘플 점 하나입니다. */
        struct Point
        {
            float3             _position{};
            float3             _up{ 0.0f, 1.0f, 0.0f };      ///< 탑승자의 위쪽 벡터이다(접선과 직교하도록 정리된 값)
            float3             _tangent{ 0.0f, 0.0f, 1.0f }; ///< 단위 접선이다(이웃 점의 중심 차분)
            float32            _distance{ 0.0f };            ///< 시작점부터의 거리(m)
            CoasterSegmentFlag _flags{ CoasterSegmentFlag::None };
        };

        CoasterTrack();

        /** @brief 점을 덧붙입니다(빌더가 씁니다). 앞 점과 거의 같은 위치이면 버립니다. */
        void appendPoint( const float3& position, const float3& up, CoasterSegmentFlag flags );
        /** @brief 거리, 접선, 위쪽 벡터를 다시 계산합니다. @p bClosed 가 true 이면 마지막 점에서 첫 점으로 이어지는 회로로 봅니다. */
        void finalize( bool bClosed );

        /** @brief 거리 @p distance 의 좌표계를 반환합니다(점 사이는 보간합니다). 점이 둘보다 적으면 기본 좌표계를 반환합니다. */
        CoasterTrackFrame sample( float32 distance ) const;
        /** @brief @p distance 를 트랙 위의 거리로 바꿉니다. 닫힌 회로는 감고, 열린 트랙은 자릅니다. */
        float32 wrapDistance( float32 distance ) const;

        /** @brief 한 바퀴(닫힌 회로) 또는 처음부터 끝까지(열린 트랙)의 길이(m)를 반환합니다. */
        float32              getLength() const { return _length; }
        bool                 isClosed() const { return _bClosed == SW_TRUE; }
        float32              getMaxHeight() const { return _maxHeight; }
        float32              getMinHeight() const { return _minHeight; }
        const vector<Point>& getPoints() const { return _listPoint; }

    private:
        vector<Point> _listPoint;
        float32       _length;
        float32       _maxHeight;
        float32       _minHeight;
        uint8         _bClosed;
    };

    // ------------------------------------------------------------------------------
    // 3) 빌더: 조각을 이어 붙여 트랙을 만든다
    // ------------------------------------------------------------------------------
    /**
     * @class CoasterTrackBuilder
     * @brief 거북이처럼 현재 위치와 진행 방향을 가지고 조각을 하나씩 이어 붙입니다.
     * @details `appendPiece` 마다 점이 쌓이고, `makeTrack( bCloseCircuit )` 이 트랙을 만들어 준다. 닫으면 끝에서 시작점으로 에르미트 연결 곡선을 더한다
     *          (끝이 이미 시작점과 같으면 더하지 않는다).
     */
    class SW_KIT_API CoasterTrackBuilder
    {
    public:
        /** @brief 점 사이의 간격(m)입니다. G 를 차분으로 구하므로 너무 넓히지 않습니다. */
        static constexpr float32 kSampleSpacing = 0.25f;

        CoasterTrackBuilder();

        /** @brief 처음 위치와 방향(요, 도)으로 되돌리고 점을 지웁니다. */
        void reset( const float3& startPosition, float32 startHeadingDegrees );
        /** @brief 조각들을 차례로 이어 붙입니다. */
        void appendPieces( const vector<CoasterTrackPiece>& listPiece );
        /** @brief 지금까지의 점으로 트랙을 만듭니다. @p bCloseCircuit 가 true 이면 시작점으로 이어 닫습니다. */
        CoasterTrack makeTrack( bool bCloseCircuit ) const;

    private:
        /** @brief 진행 방향의 수평 단위 벡터를 반환합니다. */
        float3 computeForward() const;
        /** @brief 수평 길이 @p length 동안 높이를 @p heightAt( t ) 로 바꾸며 직진하는 조각을 붙입니다(t 는 0..1). */
        void appendProfile( float32 length, float32 height, float32 riseSign, bool bHill, CoasterSegmentFlag flags );
        void appendTurn( const CoasterTrackPiece& piece, float32 directionSign );
        void appendLoop( const CoasterTrackPiece& piece );
        /** @brief 점 하나를 더합니다. 위쪽 벡터는 세계 위쪽을 접선에 직교로 맞춘 것에, 뱅크(라디안)만큼 접선 둘레로 돌린 값입니다. */
        void appendPoint( const float3& position, const float3& tangent, float32 bank, CoasterSegmentFlag flags );
        /** @brief 조각 하나를 이어 붙입니다. */
        void appendPiece( const CoasterTrackPiece& piece );

    private:
        vector<CoasterTrack::Point> _listPoint;
        float3                      _startPosition;
        float3                      _position;
        float32                     _startHeading;
        float32                     _heading;
    };

    // ------------------------------------------------------------------------------
    // 4) 승차 평가: 롤러코스터 타이쿤의 세 평가 축
    // ------------------------------------------------------------------------------
    /**
     * @brief 한 바퀴를 탄 결과입니다. 평가 셋은 0..10 이며 롤러코스터 타이쿤과 같은 축(흥분, 강도, 멀미)입니다. 식은 단순하게 따로 정했습니다.
     * @details 에어타임은 수직 G 가 0 아래인 시간이고, 뒤집힘은 좌석 위가 땅을 향했다가 돌아온 횟수이며, 낙하는 2 m 넘게 내려간 구간 수이다.
     */
    REFLECT( DevReflect )
    struct SW_KIT_API CoasterRideStats
    {
        REFLECT_BODY( DevReflect );
        static constexpr float32 kDefaultAnalyzeLimit = 600.0f; ///< 한 바퀴 분석을 멈추는 모의 시간의 기본값(초)

        float32 _lapTime{ 0.0f };
        float32 _length{ 0.0f };
        float32 _maxSpeed{ 0.0f };
        float32 _averageSpeed{ 0.0f };
        float32 _maxHeight{ 0.0f };
        float32 _maxDropHeight{ 0.0f };
        float32 _maxVerticalG{ 1.0f };
        float32 _minVerticalG{ 1.0f };
        float32 _maxLateralG{ 0.0f };
        float32 _airtime{ 0.0f };
        float32 _excitement{ 0.0f };
        float32 _intensity{ 0.0f };
        float32 _nausea{ 0.0f };
        uint32  _dropCount{ 0 };
        uint32  _inversionCount{ 0 };
        uint8   _bCompleted{ SW_FALSE }; ///< 한 바퀴를 돌아 시작점을 지났는지 나타낸다
        uint8   _bStalled{ SW_FALSE };   ///< 어디선가 멈춰 버렸는지 나타낸다(언덕을 못 넘은 경우)

        /**
         * @brief 열차를 거리 0 · 속도 0 에서 띄워 한 바퀴를 실시간 열차와 같은 물리로 돌리고 결과를 냅니다(타이쿤의 "테스트 운행").
         * @details @p maxTime 초 안에 한 바퀴를 못 돌거나 멈추면 `_bCompleted` 가 꺼진 채 끝난다.
         */
        static CoasterRideStats analyze( const CoasterTrack& track, const CoasterPhysicsParams& params, float32 maxTime = kDefaultAnalyzeLimit );

    private:
        /** @brief 측정값으로 세 평가를 채웁니다. `analyze` 가 호출하며, 측정을 따로 모은 쪽도 쓸 수 있게 공개합니다. */
        FUNCTION( TestCallable )
        static void computeRatings( CoasterRideStats& inoutStats, const CoasterRatingWeights& weights );
    };

    // ------------------------------------------------------------------------------
    // 5) 레이아웃 카탈로그: XML 의 조각 목록
    // ------------------------------------------------------------------------------
    /** @brief 이름 붙은 조각 목록 하나입니다. */
    REFLECT()
    struct SW_KIT_API CoasterLayoutDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        string _name{};
        PROPERTY()
        float32 _startHeight{ 1.0f }; ///< 스테이션 높이(m)

        PROPERTY( XMLForm = Repeated, Name = "Piece" )
        vector<CoasterTrackPiece> _listPiece{}; ///< `<Piece>` 자식에서 읽는다
        CoasterRideStats          _testRun{};   ///< 원점에 놓은 트랙의 테스트 운행이다(파일에 없다). 카탈로그가 로드할 때 한 번 돌린다 — 수만 걸음이라 짓는 프레임에 돌리지 않는다

        /** @brief 스테이션 자리 @p stationPosition 에서 `_startHeight` 만큼 올려 방향 @p headingDegrees(요, 도)로 조각을 이은 닫힌 트랙을 만듭니다. 건설과 에디터 미리보기가 같이 쓴다. */
        CoasterTrack makeTrack( const float3& stationPosition, float32 headingDegrees ) const;
    };

    /**
     * @brief 승차 평가(강도 · 멀미 · 흥분, 0..`_maxRating`)를 측정값에서 내는 계수입니다(타이쿤의 평가 공식). 공원마다 데이터로 바꾼다.
     * @details 강도 = 누르는 G × `_intensityPerPositiveG` + 띄우는 G × … + 최고 속도 / `_intensitySpeedScale`. 흥분은 강도가 `_excitementIntensityLimit`
     *          를 넘은 만큼 깎인다("너무 무서우면 안 탄다"). 규칙 자산이다 — 코스터 카탈로그의 `<Rating …/>` 한 줄이 모든 칸을 적는다(`Required`, 감사 K-4).
     */
    REFLECT()
    struct SW_KIT_API CoasterRatingWeights
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 0.0 )
        float32 _maxRating{};
        PROPERTY( Required, Min = 0.0 )
        float32 _intensityPerPositiveG{};
        PROPERTY( Required, Min = 0.0 )
        float32 _intensityPerNegativeG{};
        PROPERTY( Required, Min = 0.0 )
        float32 _intensityPerLateralG{};
        PROPERTY( Required, Min = 0.001 )
        float32 _intensitySpeedScale{}; ///< 최고 속도(m/s)를 이 값으로 나눠 강도에 더한다
        PROPERTY( Required, Min = 0.0 )
        float32 _nauseaPerLateralG{};
        PROPERTY( Required, Min = 0.0 )
        float32 _nauseaPerInversion{};
        PROPERTY( Required, Min = 0.0 )
        float32 _nauseaPerAirtime{}; ///< 에어타임 1 초가 더하는 멀미
        PROPERTY( Required, Min = 0.0 )
        float32 _nauseaPerIntensity{};
        PROPERTY( Required, Min = 0.001 )
        float32 _excitementSpeedScale{}; ///< 최고 속도(m/s)를 이 값으로 나눠 흥분에 더한다
        PROPERTY( Required, Min = 0.0 )
        float32 _excitementPerAirtime{};
        PROPERTY( Required, Min = 0.0 )
        float32 _excitementPerInversion{};
        PROPERTY( Required, Min = 0.0 )
        float32 _excitementPerDrop{};
        PROPERTY( Required, Min = 0.001 )
        float32 _excitementDropHeightScale{}; ///< 가장 큰 낙하 높이(m)를 이 값으로 나눠 흥분에 더한다
        PROPERTY( Required, Min = 0.001 )
        float32 _excitementLengthScale{}; ///< 코스 길이(m)를 이 값으로 나눠 흥분에 더한다
        PROPERTY( Required, Min = 0.0 )
        float32 _excitementIntensityLimit{}; ///< 강도가 이보다 크면 넘은 만큼 흥분을 깎는다
    };

    /**
     * @brief 열차 물리의 상수입니다. 단위는 m, s, m/s, m/s^2 입니다.
     * @details 규칙 자산이다 — 코스터 카탈로그의 `<Physics …/>` 한 줄이 모든 칸을 적고(`Required`) `<Rating …/>` 이 `_ratingWeights` 를 채운다. 없으면 카탈로그 로드가 실패한다.
     *          C++ 초기값이 없으므로 기본 생성한 값은 중력 0 · 적분 간격 0 이라 `CoasterTrain::initialize` 가 거절한다(감사 K-4 — 게임이 기본값으로 열차를 열 길이 없다).
     */
    REFLECT()
    struct SW_KIT_API CoasterPhysicsParams
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 0.001 )
        float32 _gravity{}; ///< G 의 분모라 0 보다 커야 한다
        PROPERTY( Required, Min = 0.0 )
        float32 _rollingResistance{}; ///< 구름 저항 계수 μ 이다. 감속은 μg 이다
        PROPERTY( Required, Min = 0.0 )
        float32 _dragCoefficient{}; ///< 공기 저항이다. 감속은 k·v^2 이다
        PROPERTY( Required, Min = 0.0 )
        float32 _liftSpeed{}; ///< 체인이 끄는 속도이다. 열차가 그보다 느리면 이 속도로 끈다
        PROPERTY( Required, Min = 0.0 )
        float32 _stationSpeed{}; ///< 스테이션이 맞추는 속도(출발과 도착)
        PROPERTY( Required, Min = 0.0 )
        float32 _boosterSpeed{}; ///< 부스터가 올려 주는 속도 상한
        PROPERTY( Required, Min = 0.0 )
        float32 _boosterAcceleration{};
        PROPERTY( Required, Min = 0.0 )
        float32 _brakeSpeed{}; ///< 브레이크가 내리는 속도
        PROPERTY( Required, Min = 0.0 )
        float32 _brakeDeceleration{};
        PROPERTY( Required, Min = 0.0005, Max = 0.0333334 )
        float32 _fixedStep{}; ///< 적분 간격이다(1/2000..1/30 초). `step` 은 프레임 시간을 이 간격으로 나눠 돈다
        PROPERTY( Required, Min = 0.0 )
        float32 _stallSpeed{}; ///< 승차 평가에서 이 속도보다 느리면 "거의 멈춤" 으로 본다(m/s)
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _stall{}; ///< 승차 평가에서 체인, 스테이션, 부스터 밖에서 이 시간 동안 거의 멈춰 있으면 멈춤으로 본다
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration             _gForceWarmup{};  ///< 승차 평가에서 출발 직후 이 시간 동안은 G 를 측정하지 않는다(첫 차분이 없기 때문이다)
        CoasterRatingWeights _ratingWeights{}; ///< `CoasterRideStats::analyze` 가 평가를 낼 때 쓴다(`<Rating>` 줄에서 읽는다)
    };

    /**
     * @class CoasterLayoutCatalog
     * @brief `<CoasterLayoutCatalog><Physics gravity="9.81" .../><Rating maxRating="10" .../><Layout id="..." name="..." startHeight="1"><Piece type="LiftHill" length="30" height="25"/>...` 를 읽습니다.
     * @details 조각 하나라도 틀리면(모르는 종류 · 범위 밖 값) 그 레이아웃 전체를 넣지 않는 오류다 — 조각을 빼고 이으면 다른 트랙이 된다.
     */
    class SW_KIT_API CoasterLayoutCatalog : public GameCatalog<CoasterLayoutDef, XMLCatalog<CoasterLayoutCatalog>>
    {
        friend class XMLCatalog<CoasterLayoutCatalog>;

    public:
        /** @brief 데이터 종류 이름입니다(`SW_ASSET_TYPE` 등록 줄과 팩 경로 `GamePackDataUtil::tryMakeTypePath` 가 이것을 쓴다). */
        static constexpr const utf8* kDataType = "coasters";
        /** @brief 이 데이터 종류입니다(등록은 `ThemeParkDataRegistration.cpp` 의 공유 캐시 줄이 로더를 더한다). 접미사가 없어 타입 있는 참조 `AssetRef<CoasterLayoutCatalog>` 는 경로 규칙으로 가른다. */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makePackData( kDataType, {} );

        CoasterLayoutCatalog();

        /** @brief 열차 물리 상수와 평가 계수(`<Physics>` · `<Rating>`)입니다. 로드에 성공한 카탈로그는 반드시 두 줄을 가진다. */
        const CoasterPhysicsParams& getPhysics() const { return _physics; }

    private:
        static constexpr const utf8* kXMLRootName = "CoasterLayoutCatalog"; ///< XML 루트 원소 이름이다(`XMLCatalog` 이 사용한다)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        /** @brief `<Layout>` 과 그 `<Piece>` 를 스키마로 읽습니다. 오류면 넣지 않고 false 입니다(오류는 이름과 함께 남긴다). */
        [[nodiscard]] bool loadLayout( const XMLNode& node, ValidationContext& context );
        /** @brief `<Physics>` 한 줄을 읽습니다. 칸이 빠졌거나 범위 밖이면 false 입니다. */
        [[nodiscard]] bool loadPhysics( const XMLNode& node, ValidationContext& context );
        /** @brief `<Rating>` 한 줄을 읽습니다. 칸이 빠졌거나 범위 밖이면 false 입니다. */
        [[nodiscard]] bool loadRating( const XMLNode& node, ValidationContext& context );
        /** @brief 레이아웃마다 테스트 운행을 돌려 `_testRun` 을 채웁니다. 물리 · 평가 계수를 다 읽은 뒤에 부릅니다. */
        void runTestRides();

    private:
        CoasterPhysicsParams _physics;
        int32                _physicsCount; ///< 읽은 `<Physics>` 줄 수(1 이상이어야 로드가 성공한다)
        int32                _ratingCount;  ///< 읽은 `<Rating>` 줄 수(1 이상이어야 로드가 성공한다)
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<CoasterLayoutCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, CoasterLayoutCatalog );
} // namespace sw
