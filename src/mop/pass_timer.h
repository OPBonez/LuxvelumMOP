#pragma once

#include <d3d11.h>

namespace mop
{
constexpr int kMostTimedParts = 4;

struct PassCost
{
    float milliseconds = 0.0f;
    float parts[kMostTimedParts] = {};
    unsigned frames = 0;
};

class PassTimer
{
public:
    void Begin(ID3D11DeviceContext* context);
    void Mark(ID3D11DeviceContext* context, int part);
    void End(ID3D11DeviceContext* context);
    float TakeMilliseconds(unsigned& frames);
    PassCost TakeCost();
    void Release();

private:
    enum class State
    {
        Idle,
        Open,
        Waiting
    };

    bool EnsureQueries(ID3D11DeviceContext* context);
    void ReleaseQueries();
    void Collect(ID3D11DeviceContext* context);

    State m_state = State::Idle;
    bool m_failed = false;
    ID3D11Query* m_disjoint = nullptr;
    ID3D11Query* m_begin = nullptr;
    ID3D11Query* m_end = nullptr;
    ID3D11Query* m_marks[kMostTimedParts] = {};
    bool m_marked[kMostTimedParts] = {};
    float m_parts[kMostTimedParts] = {};
    float m_total = 0.0f;
    unsigned m_measured = 0;
};
}
