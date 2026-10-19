package com.windroid.protocol

object Protocol {
    const val VERSION = 1
    const val HELLO = "hello"
    const val PAIRING_REQUEST = "pairing_request"
    const val SESSION_OFFER = "session_offer"
    const val SESSION_ANSWER = "session_answer"
    const val ICE_CANDIDATE = "ice_candidate"
    const val INPUT_EVENT = "input_event"
    const val SESSION_CLOSE = "session_close"
}
