// MacChat's backend: put your API code here.
//
// This file is intentionally empty. MacChat (the window) calls these four functions and nothing
// else; the contract, with every event type, is described in macchat_api.h. Until Configured()
// returns true, MacChat plays its built-in demo instead (marked "Demo" in the window).
//
// A typical streaming implementation of Reply():
//
//     Event e;
//     // for each chunk your API streams back:
//     //   reasoning chunk   -> e.type = EventType::ThinkingDelta; e.text = chunk; emit(e);
//     //   answer chunk      -> e.type = EventType::TextDelta;     e.text = chunk; emit(e);
//     //   tool call starts  -> e.type = EventType::ToolStart; e.id = callId; e.tool = ToolKind::Command;
//     //                        e.detail = L"npm test"; emit(e);
//     //   tool call output  -> e.type = EventType::ToolOutput; e.id = callId; e.text = output; emit(e);
//     //   tool call ends    -> e.type = EventType::ToolEnd; e.id = callId; e.ok = true; emit(e);
//     //   if (stop) break;  // the user pressed Stop
//     e = Event{}; e.type = EventType::Done; emit(e);
//
// MacChat never adds networking of its own. Use whatever HTTP library you like here (WinHTTP is
// already part of Windows; link it in build-mingw.sh with -lwinhttp if you use it).
#include "macchat_api.h"

namespace macchat {

bool Configured() {
    // TODO: return true once Models() and Reply() talk to your API.
    return false;
}

std::vector<ModelInfo> Models() {
    // TODO: return the models your API offers, for example:
    //   ModelInfo m;
    //   m.id = L"my-model-id"; m.name = L"My Model"; m.provider = L"My Provider";
    //   m.efforts = {L"low", L"medium", L"high", L"max"}; m.defaultEffort = 1;
    //   return {m};
    return {};
}

void Reply(const Request& request, const EventSink& emit, const std::atomic<bool>& stop) {
    // TODO: send request.history to request.model with request.effort and stream the answer
    // back through emit(), as described above and in macchat_api.h.
    (void)request;
    (void)stop;
    Event e;
    e.type = EventType::Error;
    e.text = L"No API is connected yet. Add yours in src/macchat_api.cpp.";
    emit(e);
}

void Stop() {
    // TODO: abort the request that Reply() is waiting on, if your HTTP code needs that.
}

} // namespace macchat
