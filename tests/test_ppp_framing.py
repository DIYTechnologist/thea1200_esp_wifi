#!/usr/bin/env python3
"""
Host-only unit tests for the PPP HDLC framing/FCS logic in tools/ppp_probe.py.
No hardware required. Run: python3 tests/test_ppp_framing.py

These guard the byte-level correctness that the on-wire probe depends on:
FCS-16 computation, escape/unescape round-tripping, and that a built LCP
Configure-Request frame carries a valid FCS and the advertised ACCM.
"""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import ppp_probe as P

GOOD_FCS = 0xF0B8  # RFC 1662 "good FCS" residual over data+FCS field


def fcs_residual(data):
    """Non-complemented running FCS; over (payload + transmitted FCS) it must
    equal the magic GOOD_FCS when the frame is intact."""
    fcs = 0xFFFF
    for b in data:
        fcs ^= b
        for _ in range(8):
            fcs = (fcs >> 1) ^ 0x8408 if (fcs & 1) else (fcs >> 1)
    return fcs


def test_fcs_good_residual():
    payload = bytes([0xFF, 0x03, 0xC0, 0x21, 0x01, 0x01, 0x00, 0x04])
    fcs = P.fcs16(payload)
    wire = payload + bytes([fcs & 0xFF, (fcs >> 8) & 0xFF])
    assert fcs_residual(wire) == GOOD_FCS, "FCS residual check failed"


def test_escape_roundtrip_all_bytes():
    # A payload containing every byte value must survive frame()->unframe().
    payload = bytes(range(256))
    framed = P.frame(payload)
    assert framed[0] == P.FLAG and framed[-1] == P.FLAG
    frames = P.unframe(framed)
    assert len(frames) == 1, f"expected 1 frame, got {len(frames)}"
    body = frames[0]
    # body = payload + 2 FCS bytes
    assert body[:-2] == payload, "payload corrupted through escape/unescape"
    fcs = P.fcs16(payload)
    assert body[-2] == (fcs & 0xFF) and body[-1] == ((fcs >> 8) & 0xFF)


def test_control_chars_escaped_when_accm_all():
    # With TX_ESCAPE_ACCM = 0xFFFFFFFF every control char 0x00-0x1F is escaped.
    assert P.TX_ESCAPE_ACCM == 0xFFFFFFFF
    for b in range(0x20):
        assert P.must_escape(b), f"control char {b:#x} should be escaped"
    assert P.must_escape(P.FLAG) and P.must_escape(P.ESC)
    assert not P.must_escape(0x41)  # 'A' not escaped


def test_lcp_confreq_valid_and_advertises_accm():
    f = P.build_lcp_confreq()
    assert f[0] == P.FLAG and f[-1] == P.FLAG
    body = P.unframe(f)[0]
    # protocol LCP after FF 03
    assert body[0] == 0xFF and body[1] == 0x03
    assert body[2] == 0xC0 and body[3] == 0x21
    # FCS valid
    assert fcs_residual(body) == GOOD_FCS
    # ACCM option (type 2, len 6) value 0x000A0000 present in LCP info
    lcp = body[4:-2]
    assert bytes([0x02, 0x06, 0x00, 0x0A, 0x00, 0x00]) in lcp, "ACCM option missing"
    assert P.ADVERTISED_ACCM == 0x000A0000


def main():
    tests = [v for k, v in sorted(globals().items()) if k.startswith("test_")]
    failed = 0
    for t in tests:
        try:
            t()
            print(f"PASS {t.__name__}")
        except AssertionError as e:
            failed += 1
            print(f"FAIL {t.__name__}: {e}")
    print(f"\n{len(tests) - failed}/{len(tests)} passed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
