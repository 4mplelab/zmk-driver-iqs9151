"""Reject names that edtlib silently excludes from generated DT properties."""
import sys

sys.path.insert(0, sys.argv[1])
from devicetree import dtlib

tree = dtlib.DT(sys.argv[2])
invalid = False
for node in tree.node_iter():
    compatible = node.props.get("compatible")
    if compatible is None or "azoteq,iqs9151" not in compatible.to_strings():
        continue
    for old in ("rx-map", "tx-map", "alp-rx-map", "alp-tx-map"):
        if old in node.props:
            new = old.removesuffix("-map") + "-channels"
            print(f"{node.path}: {old} is not supported by Zephyr; use {new}",
                  file=sys.stderr)
            invalid = True
sys.exit(1 if invalid else 0)
