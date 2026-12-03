#pragma once

// Whether someone wears the headset (XR_EXT_user_presence). Unknown: the
// runtime or the headset can't tell, or hasn't yet.
enum class Presence { Unknown, TakenOff, Worn };
