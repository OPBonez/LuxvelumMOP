#include "pass_timer.h"

namespace mop
{
namespace
{
constexpr float kMillisecondsPerSecond = 1000.0f;

void SafeRelease(ID3D11Query*& query)
{
    if (query)
    {
        query->Release();
        query = nullptr;
    }
}
}

void PassTimer::ReleaseQueries()
{
    SafeRelease(m_disjoint);
    SafeRelease(m_begin);
    SafeRelease(m_end);
}

bool PassTimer::EnsureQueries(ID3D11DeviceContext* context)
{
    if (m_end)
    {
        return true;
    }
    if (m_failed)
    {
        return false;
    }
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    D3D11_QUERY_DESC disjoint = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    D3D11_QUERY_DESC stamp = {D3D11_QUERY_TIMESTAMP, 0};
    m_failed = FAILED(device->CreateQuery(&disjoint, &m_disjoint)) || FAILED(device->CreateQuery(&stamp, &m_begin)) ||
               FAILED(device->CreateQuery(&stamp, &m_end));
    device->Release();
    if (m_failed)
    {
        ReleaseQueries();
    }
    return !m_failed;
}

void PassTimer::Collect(ID3D11DeviceContext* context)
{
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock = {};
    UINT64 begin = 0;
    UINT64 end = 0;
    if (context->GetData(m_disjoint, &clock, sizeof(clock), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
        context->GetData(m_begin, &begin, sizeof(begin), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
        context->GetData(m_end, &end, sizeof(end), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
    {
        return;
    }
    m_state = State::Idle;
    if (!clock.Disjoint && clock.Frequency > 0 && end >= begin)
    {
        m_total += static_cast<float>(end - begin) / static_cast<float>(clock.Frequency) * kMillisecondsPerSecond;
        ++m_measured;
    }
}

void PassTimer::Begin(ID3D11DeviceContext* context)
{
    if (!EnsureQueries(context))
    {
        return;
    }
    if (m_state == State::Waiting)
    {
        Collect(context);
    }
    if (m_state == State::Idle)
    {
        context->Begin(m_disjoint);
        context->End(m_begin);
        m_state = State::Open;
    }
}

void PassTimer::End(ID3D11DeviceContext* context)
{
    if (m_state == State::Open)
    {
        context->End(m_end);
        context->End(m_disjoint);
        m_state = State::Waiting;
    }
}

float PassTimer::TakeMilliseconds(unsigned& frames)
{
    frames = m_measured;
    const float mean = m_measured > 0 ? m_total / static_cast<float>(m_measured) : 0.0f;
    m_total = 0.0f;
    m_measured = 0;
    return mean;
}

void PassTimer::Release()
{
    ReleaseQueries();
    m_state = State::Idle;
    m_failed = false;
}
}
