#include "fog_timer.h"

namespace mop
{
namespace
{
constexpr float kMillisecondsPerSecond = 1000.0f;

enum class TimerState
{
    Idle,
    Open,
    Waiting
};

TimerState g_state = TimerState::Idle;
bool g_failed = false;
ID3D11Query* g_disjoint = nullptr;
ID3D11Query* g_begin = nullptr;
ID3D11Query* g_end = nullptr;
float g_total = 0.0f;
unsigned g_measured = 0;

void SafeRelease(ID3D11Query*& query)
{
    if (query)
    {
        query->Release();
        query = nullptr;
    }
}

bool EnsureQueries(ID3D11DeviceContext* context)
{
    if (g_end)
    {
        return true;
    }
    if (g_failed)
    {
        return false;
    }
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    D3D11_QUERY_DESC disjoint = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    D3D11_QUERY_DESC stamp = {D3D11_QUERY_TIMESTAMP, 0};
    g_failed = FAILED(device->CreateQuery(&disjoint, &g_disjoint)) || FAILED(device->CreateQuery(&stamp, &g_begin)) ||
               FAILED(device->CreateQuery(&stamp, &g_end));
    device->Release();
    if (g_failed)
    {
        SafeRelease(g_disjoint);
        SafeRelease(g_begin);
        SafeRelease(g_end);
    }
    return !g_failed;
}

void Collect(ID3D11DeviceContext* context)
{
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock = {};
    UINT64 begin = 0;
    UINT64 end = 0;
    if (context->GetData(g_disjoint, &clock, sizeof(clock), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
        context->GetData(g_begin, &begin, sizeof(begin), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
        context->GetData(g_end, &end, sizeof(end), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
    {
        return;
    }
    g_state = TimerState::Idle;
    if (!clock.Disjoint && clock.Frequency > 0 && end >= begin)
    {
        g_total += static_cast<float>(end - begin) / static_cast<float>(clock.Frequency) * kMillisecondsPerSecond;
        ++g_measured;
    }
}
}

void BeginFogTimer(ID3D11DeviceContext* context)
{
    if (!EnsureQueries(context))
    {
        return;
    }
    if (g_state == TimerState::Waiting)
    {
        Collect(context);
    }
    if (g_state == TimerState::Idle)
    {
        context->Begin(g_disjoint);
        context->End(g_begin);
        g_state = TimerState::Open;
    }
}

void EndFogTimer(ID3D11DeviceContext* context)
{
    if (g_state == TimerState::Open)
    {
        context->End(g_end);
        context->End(g_disjoint);
        g_state = TimerState::Waiting;
    }
}

float TakeFogMilliseconds(unsigned& frames)
{
    frames = g_measured;
    const float mean = g_measured > 0 ? g_total / static_cast<float>(g_measured) : 0.0f;
    g_total = 0.0f;
    g_measured = 0;
    return mean;
}

void ReleaseFogTimer()
{
    SafeRelease(g_disjoint);
    SafeRelease(g_begin);
    SafeRelease(g_end);
    g_state = TimerState::Idle;
    g_failed = false;
}
}
