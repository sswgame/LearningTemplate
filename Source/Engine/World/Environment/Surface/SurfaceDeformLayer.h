/**
 * @file SurfaceDeformLayer.h
 * @brief 표면 변형 층의 GPU 상태와 시뮬레이션입니다 — 한 변이 `Desc::_extent` m 인 정사각 창의 칸마다 지면 기준 높이 · 젖음 · 수면 물결을 컴퓨트(`surface/surface_deform_simulate.hlsl`)로 풉니다.
 * @details 게임 스레드는 받은 도장 · 젖은 자국 · 물결을 목록으로 넣고(`stamp` · `printWet` · `pressRipple`) 프레임마다 창과 시각을 게시한다(`publishFrame`). 칸의 값은 GPU 에만 있다.
 *          렌더 스레드의 차례는 `beginFrame`(그 프레임까지의 입력을 꺼내 풀 타일을 정한다 — 엔진 상수 시드 앞) → `updateRHI`(버퍼 · 텍스처 갖추기 · 작업 올리기 — 기록 전) → `simulate`(디스패치 — 프레임 시작)다.
 *          식(도장 모양 · 겹침 · 메우기 · 물결 계수)은 셰이더와 테스트가 함께 읽는 `shared/surface/surface_deform_math.hlsli`, 번호 · 텍스처 칸 담기는 `surface_deform_params.h` 에 있다.
 *
 *          - 자국은 타일(`SW_SURFACE_TILE_SIZE` 칸 정사각) 풀에 산다. 타일은 층의 칸 격자에 붙어 있어 창이 옮겨 가도 칸을 옮기지 않는다. 자국이 있는 타일만 풀고, 다 메워질 시각이 지난 타일은 풀에 돌려준다.
 *            창을 벗어난 타일도 예산(`Desc::_storeByteBudget`)만큼 풀에 남아, 창이 돌아오면 그동안 흐른 시간만큼 메워 되살린다(되읽기가 필요 없다). 넘치면 가장 오래전에 벗어난 타일부터 버린다.
 *          - 물결은 창 크기의 높이 두 벌이다. 걸음은 고정 시간(`constant::time::kDefaultFixedStepSeconds`)으로 끊어 프레임 길이가 달라도 같은 걸음으로 푼다. 창 밖으로 나간 물결은 버린다(몇 초면 잦아든다).
 *            가장 높은 칸이 보이지 않을 만큼 낮아지는 틱을 잦아듦 계수로 미리 셈해(`FrameRecord::_calmTick`) 그 뒤에는 일하지 않는다.
 *          - 월드 원점이 옮겨 가면 칸 격자의 월드 자리(`FrameRecord::_offsetX`)만 바뀐다. 자국 · 물결은 옮기지 않는다.
 *          - 그리지 않고 진행한 프레임(시뮬레이션만 하는 프레임)의 입력은 줄에 남아 다음에 그릴 때 제 시각대로 한 번에 풀린다.
 *          - 한 씬을 여러 렌더러(주 화면 · 캡처)가 그리면 먼저 그리는 쪽이 풀고 나머지는 같은 텍스처를 읽는다.
 *          - 장치를 잃으면 자국도 잃는다(다시 만든 장치는 빈 층에서 시작한다). 컴퓨트가 없는 장치에는 층이 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/ThreadRole.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIRenderResource.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureSlot.h"
#include "Engine/World/Environment/Surface/SurfaceStampDef.h"

#include "shared/common/root_constant_blocks.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IRHICommandList;
    class IRHIDevice;
    class RHIUploadPhase;
    struct ComputePipeline;

    /**
     * @class SurfaceDeformLayer
     * @brief 표면 변형 층 하나입니다(파일 머리말 참고). 씬 서브시스템(`SurfaceDeformSubsystem`)과 렌더 패킷이 나눠 쥔다.
     */
    REFLECT( DevReflect )
    class SW_API SurfaceDeformLayer final : public RHIRenderResource
    {
    public:
        REFLECT_BODY( DevReflect );

        /** @brief 층의 크기와 물결의 성질입니다(표면 종류 표 `SurfaceTypeCatalog` 의 칸). */
        struct Desc
        {
            uint32  _resolution{ 0 };       ///< 창 한 변의 칸 수
            float32 _extent{ 0.0f };        ///< 창 한 변(m)
            float32 _depthRange{ 0.0f };    ///< 텍스처가 담는 높이 범위(m)
            uint32  _storeByteBudget{ 0 };  ///< 창 밖 타일을 남겨 둘 GPU 메모리(바이트, 0 = 버린다)
            float32 _rippleSpeed{ 0.0f };   ///< 물결이 퍼지는 속도(m/s, 0 = 물결 끔)
            float32 _rippleDamping{ 0.0f }; ///< 물결이 잦아드는 빠르기(1/s — 고리의 높이가 2 / 이 값 초마다 1/e 로 준다)
        };

        /** @brief 찍을 도장 하나입니다. 도장 데이터는 값으로 든다 — 찍기 전에 넘긴 쪽이 사라져도 된다. */
        struct StampCommand
        {
            SurfaceStampDef _def{};
            float2          _center{};       ///< 월드 (x, z)
            float32         _yaw{ 0.0f };    ///< 라디안, +Z 앞
            float32         _length{ 0.0f }; ///< Trail 이 두 점 사이에 찍힐 때의 길이(m, 0 = 도장의 길이)
            float32         _phase{ 0.0f };  ///< Funnel 홈의 회전(라디안)
        };

        /** @brief 풀의 타일 하나입니다. 배열 번호가 상태 버퍼의 자리다. */
        struct Tile
        {
            float64 _stateTime{ 0.0 };      ///< GPU 상태가 풀린 시각(`FrameRecord::_clock`)
            float64 _expireTime{ 0.0 };     ///< 마지막 자국까지 다 메워지고 마르는 시각
            uint64  _lastWindowSerial{ 0 }; ///< 창에 마지막으로 걸친 프레임 — 예산이 넘치면 작은 것부터 버린다
            int32   _tileX{ 0 };            ///< 층의 칸 격자에서 타일 번호(칸 번호 / `SW_SURFACE_TILE_SIZE` 의 내림)
            int32   _tileZ{ 0 };
            bool    _bUsed{ false };
            bool    _bFresh{ false }; ///< 아직 풀지 않아 GPU 상태가 정해지지 않았다
        };

        /** @brief 자국 하나(도장 · 젖은 자국)를 셰이더가 읽는 모양으로 푼 것입니다. 자리는 층의 좌표(월드 − `FrameRecord::_offsetX` · `_offsetZ`)다. */
        struct Mark
        {
            float64 _centerX{ 0.0 };
            float64 _centerZ{ 0.0 };
            float64 _time{ 0.0 };       ///< 찍은 시각(`FrameRecord::_clock`)
            float64 _expireTime{ 0.0 }; ///< 다 메워지는 시각
            uint64  _serial{ 0 };       ///< 이 자국을 처음 그리는 프레임
            float2  _forward{};         ///< 앞 방향(월드 x · z, 단위 길이)
            float2  _size{};            ///< 너비 · 길이(m)
            float32 _reach{ 0.0f };     ///< 바뀌는 칸이 있을 수 있는 가장 먼 거리(m)
            float32 _amount{ 0.0f };    ///< 도장의 깊이(m) 또는 젖음(0..1)
            float32 _rimHeight{ 0.0f };
            float32 _rimWidth{ 0.0f };
            float32 _fadeSpeed{ 0.0f }; ///< 메워지는 속도(m/s) 또는 마르는 속도(1/s)
            float32 _phase{ 0.0f };
            float32 _armCount{ 0.0f };
            uint32  _type{ 0 }; ///< `SW_SURFACE_MARK_*`
        };

        /** @brief 게시한 프레임 하나입니다. */
        struct FrameRecord
        {
            vector<Mark> _listHeld{};     ///< 붙잡은 도장 — 프레임마다 다시 찍힌다
            float64      _clock{ 0.0 };   ///< 층이 흘린 게임 시간(s)
            float64      _offsetX{ 0.0 }; ///< 층의 좌표에서 월드로 옮기는 값(월드 원점 이동의 누계, m)
            float64      _offsetZ{ 0.0 };
            uint64       _serial{ 0 };
            uint64       _rippleTick{ 0 }; ///< 물결이 걸은 고정 시간 수(누계)
            uint64       _calmTick{ 0 };   ///< 이 틱부터 수면이 잔잔하다
            uint32       _rippleWave{ 0 }; ///< 잔잔한 수면에서 다시 일어난 횟수 — 바뀌면 남은 물결을 버리고 시작한다
            int32        _cellX{ 0 };      ///< 창의 첫 칸(층의 칸 격자)
            int32        _cellZ{ 0 };

            /** @brief 아직 물결이 일고 있는지입니다. */
            bool isRippleActive() const { return _rippleTick < _calmTick; }
        };

        /** @brief 창을 @p center(월드 x · z) 둘레에 두고 만듭니다. 물결 속도는 칸 크기에서 풀 수 있어야 한다(`SurfaceTypeCatalog::postLoad` 가 본다). */
        SurfaceDeformLayer( const Desc& desc, const float2& center );
        ~SurfaceDeformLayer() override;

        // ------------------------------------------------------------------------------
        // 1) 게임 스레드
        // ------------------------------------------------------------------------------
        /** @brief 도장 하나를 넣습니다. 창 밖 칸은 버린다. */
        void stamp( const StampCommand& command );
        /** @brief 타원(너비 × 길이 @p size, m) 젖은 자국을 넣습니다. 가운데가 @p wetness(0..1)이고 @p drySpeed(1/s)로 마른다. 넣었으면 true 입니다. */
        bool printWet( const float2& center, float32 yaw, const float2& size, float32 wetness, float32 drySpeed );
        /** @brief 물결 @p def 를 @p center(월드 x · z) 수면에 넣습니다. 창 안쪽 칸을 누르지 않으면(창 밖 · 물결 끔) 아무것도 하지 않고 false 입니다. */
        bool pressRipple( const SurfaceRippleDef& def, const float2& center );
        /** @brief 창의 가운데(월드 x · z)입니다. */
        float2 getWindowCenter() const;
        /** @brief 창의 가운데를 @p center 가까이(칸 단위)로 옮깁니다. */
        void moveWindow( const float2& center );
        /** @brief 월드 원점 이동만큼 층 전체의 월드 자리를 옮깁니다. */
        void applyWorldOffset( float32 deltaX, float32 deltaZ );
        /**
         * @brief 시간을 @p deltaTime 만큼 흘리고 프레임 하나를 게시합니다. @p listHeld 는 붙잡은 도장(이번 시각의 자리)이다.
         * @return 렌더 패킷이 실을 프레임 번호입니다. 그 뒤에 넣은 자국은 다음 번호의 것이다.
         */
        uint64      publishFrame( float32 deltaTime, span<const StampCommand> listHeld );
        const Desc& getDesc() const { return _desc; }

        // ------------------------------------------------------------------------------
        // 2) 렌더 스레드
        // ------------------------------------------------------------------------------
        /**
         * @brief 프레임 @p frameSerial 까지의 입력을 꺼내 풀 타일과 물결 걸음을 정합니다. 이미 푼 프레임이면 아무것도 하지 않는다.
         * @details 앞에 정한 것을 아직 디스패치하지 못했으면(PSO 준비 전) 새 입력은 줄에 둔 채 그것부터 푼다. @p bSupported 가 거짓이면(컴퓨트 없음) 꺼내 버린다.
         */
        void beginFrame( uint64 frameSerial, bool bSupported );
        /** @brief 정한 것이 있으면 버퍼 · 텍스처를 갖추고 작업을 올립니다. 못 갖추면 오류를 남기고 빈 층에서 다시 시작한다. */
        void updateRHI( const RHIUploadPhase& phase );
        /** @brief 정한 것을 디스패치합니다(렌더 패스 밖). */
        void simulate( IRHICommandList& cmd, const ComputePipeline& pipeline );
        /** @brief 엔진 상수 `g_SurfaceDeformParams` 값입니다 — (창 최소 x, 창 최소 z, 1 / 창 너비, 깊이 범위). 텍스처에 값이 없으면 0 이다. */
        float4 makeShaderParams() const;
        /** @brief 셰이더가 읽을 텍스처입니다. 한 번도 풀지 않았으면 nullptr 입니다. */
        const RHITextureSlot* findLayerTexture() const { return _bHasState == SW_TRUE ? &_output : nullptr; }

        void releaseRHI( IRHIDevice* pDevice ) override;
        void clearRHI( IRHIDevice* pDevice ) override;

    private:
        /** @brief 물결을 누른 자리 하나입니다(층의 좌표). */
        struct RipplePress
        {
            float64 _centerX{ 0.0 };
            float64 _centerZ{ 0.0 };
            uint64  _serial{ 0 };
            uint64  _tick{ 0 }; ///< 이 틱의 걸음 앞에서 누른다
            float32 _radius{ 0.0f };
            float32 _depth{ 0.0f };
            uint32  _wave{ 0 };
        };

        /** @brief 물결 디스패치 하나입니다 — 준비(지우기 · 누르기) 뒤에 걸음 `_stepCount` 번. */
        struct RippleBatch
        {
            uint32 _pressBegin{ 0 }; ///< `_listPress` 안 번호
            uint32 _pressCount{ 0 };
            uint32 _stepCount{ 0 };
            int32  _shiftX{ 0 };
            int32  _shiftZ{ 0 };
            bool   _bReset{ false };
            bool   _bPrepares{ false }; ///< 준비 디스패치가 있다(없으면 걸음만)
        };

        /** @brief 이번에 푸는 타일 하나입니다. */
        struct TileJob
        {
            int32  _tileX{ 0 };
            int32  _tileZ{ 0 };
            uint32 _slot{ 0 };      ///< 풀 번호. 자국 없이 텍스처만 쓰는 타일은 `kNoSlot` 이다
            uint32 _markBegin{ 0 }; ///< `_listTileMark` 안 번호
            uint32 _markCount{ 0 };
        };

        /** @brief 칸 (@p tileX, @p tileZ) 타일을 찾습니다. 없으면 창에 걸친 타일만 새로 잡고(@p time 부터 푼다), 창 밖이면 nullopt 입니다. */
        optional<uint32> acquireTile( int32 tileX, int32 tileZ, float64 time );
        void             releaseTile( uint32 slot );
        /** @brief 타일이 이번 창에 걸치는지입니다. */
        bool isInWindow( int32 tileX, int32 tileZ ) const;
        /** @brief 창을 벗어난 타일이 예산을 넘으면 오래전에 벗어난 것부터 버립니다. 풀의 칸은 창의 타일 수 + 예산이라, 부른 뒤에는 창의 타일을 늘 잡을 수 있다. */
        void trimStoredTiles();
        /** @brief 이번 프레임의 자국을 타일마다 나눠 `_listTileMark` 에 (풀 번호, 받은 차례) 순으로 모읍니다. */
        void collectTileMarks();
        /** @brief 물결의 준비 · 걸음 차례를 `_listRippleBatch` 에 정합니다. 수면이 잔잔하면 비운다. */
        void planRipple();
        /** @brief 풀 타일을 `_listTileJob` 에 정하고 다 메워진 타일을 돌려줍니다. @p bWholeWindow 면 창의 모든 타일을 쓴다. */
        void planTiles( bool bWholeWindow );
        /** @brief 정한 것을 셰이더의 작업 버퍼 원소로 씁니다. */
        void writeJobs();
        /** @brief 줄에서 프레임 @p frameSerial 까지의 입력을 꺼냅니다. 새 프레임이 없으면 false 입니다. */
        [[nodiscard]] bool takeInputs( uint64 frameSerial );
        [[nodiscard]] bool ensureBuffers( IRHIDevice& device );
        /** @brief 버퍼 · 텍스처를 놓고 풀과 물결을 빈 층으로 되돌립니다. @p pDevice 가 없으면 핸들만 잊는다. */
        void resetState( IRHIDevice* pDevice );
        /** @brief 넣은 자국의 층 좌표 · 시각 · 번호를 채워 줄에 넣습니다. */
        void queueMark( Mark&& mark );
        Mark makeMark( const StampCommand& command ) const;

    private:
        static constexpr uint32 kNoSlot = constant::InvalidIndex::kUint32;

        const Desc _desc;
        float32    _texelSize;      ///< 칸 한 변(m)
        uint32     _windowTileSpan; ///< 창 한 변이 걸칠 수 있는 타일 수의 상한
        uint32     _storedTileMax;  ///< 창 밖에 남겨 둘 타일 수

        // 게임 스레드
        FrameRecord _next;            ///< 다음에 게시할 프레임(지금까지의 시각 · 창)
        float32     _rippleRemainder; ///< 고정 시간으로 끊고 남은 시간(s)

        mutable mutex                        _mutex;
        vector<Mark> _listQueuedMark         SW_GUARDED_BY( _mutex ); ///< 아직 그리지 않은 자국(받은 차례)
        vector<RipplePress> _listQueuedPress SW_GUARDED_BY( _mutex );
        vector<FrameRecord> _listQueuedFrame SW_GUARDED_BY( _mutex );

        // 렌더 스레드
        FrameRecord _frame; ///< 마지막으로 꺼낸 프레임
        PROPERTY( NoSave )
        vector<Tile>                  _listTile;
        vector<uint32>                _listFreeSlot;
        unordered_map<uint64, uint32> _mapTileSlot; ///< 타일 번호 쌍 → 풀 번호
        PROPERTY( NoSave )
        vector<Mark>        _listMark; ///< 이번에 찍을 자국(받은 차례, 붙잡은 도장이 뒤)
        vector<RipplePress> _listPress;
        vector<uint64>      _listTileMark; ///< (풀 번호 << 32) | `_listMark` 번호
        vector<RippleBatch> _listRippleBatch;
        vector<TileJob>     _listTileJob;
        PROPERTY( NoSave )
        vector<float4>                         _listJobElement; ///< 작업 버퍼에 올릴 원소(타일 → 자국 → 물결)
        RHIStructuredBuffer                    _state;          ///< 타일 풀의 칸(칸마다 float 넷) 뒤에 물결 두 벌
        RHIStructuredBuffer                    _jobs;
        RHITextureSlot                         _output;       ///< 셰이더가 샘플하는 RGBA8 텍스처
        IRHIDevice*                            _pDevice;      ///< 자원을 만든 장치(없으면 nullptr)
        shadermath::SurfaceDeformRootConstants _constants;    ///< 디스패치가 함께 쓰는 루트 상수(모드 · 출력 번호는 디스패치가 채운다)
        uint64                                 _rippleTick;   ///< GPU 물결이 걸은 틱
        uint32                                 _rippleWave;   ///< GPU 물결이 든 횟수(`FrameRecord::_rippleWave`)
        uint32                                 _stepsPerTick; ///< 고정 시간 하나를 나누는 걸음 수(0 = 물결 끔)
        PROPERTY( NoSave )
        uint8 _bPlanned    : 1; ///< 정했으나 아직 디스패치하지 않았다
        uint8 _bHasState   : 1; ///< 텍스처에 이 층의 값이 있다
        uint8 _bRippleLive : 1; ///< GPU 물결이 `_rippleTick` 까지 풀려 있다
    };
} // namespace sw
