#!/usr/bin/env python3
"""Rank a panel's engineering estimates. All criteria use 1 (worst) to 5 (best)."""
import argparse
from collections import Counter
import json
import math
from pathlib import Path

BALLOTS = Path(__file__).resolve().parents[1] / "harness-engineering/design_votes.json"


def disagreement(scores):
    """Entropy in bits of one criterion's empirical rating distribution."""
    probabilities = [n / len(scores) for n in Counter(scores).values()]
    return -sum(p * math.log2(p) for p in probabilities)


def rank(panel, weights=None):
    criteria = panel["criteria"]
    if weights is None:
        weights = panel["weights"]
    if (not criteria or len(criteria) != len(set(criteria)) or
            len(criteria) != len(weights) or
            any(type(w) is not int or w < 0 for w in weights) or not sum(weights)):
        raise ValueError("use one nonnegative integer per criterion and a nonzero total")
    proposals = panel["proposals"]
    if not proposals or len({p["name"] for p in proposals}) != len(proposals):
        raise ValueError("expected distinct proposals")
    panelists = set(proposals[0]["votes"])
    if len(panelists) < 2:
        raise ValueError("at least two voters required")
    results = []
    for proposal in proposals:
        votes = proposal["votes"]
        if set(votes) != panelists:
            raise ValueError("each proposal needs exactly the same panel")
        if any(len(row) != len(weights) or
               any(type(x) is not int or not 1 <= x <= 5 for x in row)
               for row in votes.values()):
            raise ValueError("every voter must score each criterion from 1 to 5")
        columns = list(zip(*votes.values()))
        total = sum(w * sum(scores) for w, scores in zip(weights, columns))
        entropy = sum(w * disagreement(scores) for w, scores in zip(weights, columns))
        results.append((proposal["name"], total / (sum(weights) * len(panelists)),
                        2 ** (entropy / sum(weights))))
    # Perplexity describes disagreement, never a reward for unanimity.
    return sorted(results, key=lambda row: (-row[1], row[0]))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ballots", type=Path, default=BALLOTS)
    parser.add_argument("--weights", type=int, nargs="+",
                        help="relative integer weights in the ballot's criterion order")
    args = parser.parse_args()
    try:
        panel = json.loads(args.ballots.read_text())
        rows = rank(panel, args.weights)
    except (KeyError, TypeError, OSError, ValueError) as exc:
        parser.error(str(exc))
    print("Score / 5   Rating perplexity   Proposal")
    for name, score, spread in rows:
        print(f"{score:9.3f}   {spread:17.2f}   {name}")


if __name__ == "__main__":
    main()
