//
//     Minotaur -- It's only 1/2 bull
//
//     (C)opyright 2010 - 2025 The Minotaur Team.
//

/**
 * \file AbsHandler.h
 * \brief Declare the handler for functions of type y = |x|.
 * \author Neeraj Kumar, IIT Bombay
 */

#ifndef MINOTAURABSHANDLER_H
#define MINOTAURABSHANDLER_H

#include <cmath>
#include "Handler.h"
#include "Types.h"

namespace Minotaur {

  class Timer;

  class AbsHandler : public Handler {
  public:
    AbsHandler(EnvPtr env, ProblemPtr problem);
    ~AbsHandler();

    /**
     * Register y = |x| with the handler.
     * ivar: input variable x, ovar: output variable y.
     * Only sense 'E' (y = |x|) is supported.
     */
    void addConstraint(ConstraintPtr newcon, ConstVariablePtr ivar,
                       ConstVariablePtr ovar, char sense = 'E');

    // base class method -- not used here
    void addConstraint(ConstraintPtr) override { assert(0); }

    void relaxInitFull(RelaxationPtr, SolutionPool *, bool *) override {}
    void relaxInitInc(RelaxationPtr rel, SolutionPool *, bool *is_inf) override;
    void relaxNodeFull(NodePtr, RelaxationPtr, bool *) override {}
    void relaxNodeInc(NodePtr node, RelaxationPtr rel,
                      bool *is_infeasible) override;

    bool isFeasible(ConstSolutionPtr sol, RelaxationPtr rel,
                    bool &should_prune, double &inf_meas) override;

    // No cuts: the relaxation is exact once x is on one side of 0
    void separate(ConstSolutionPtr sol, NodePtr node, RelaxationPtr rel,
                  CutManager *cutman, SolutionPoolPtr s_pool,
                  ModVector &p_mods, ModVector &r_mods, bool *sol_found,
                  SeparationStatus *status) override;

    void getBranchingCandidates(RelaxationPtr rel, const DoubleVector &x,
                                ModVector &mods, BrVarCandSet &cands,
                                BrCandVector &gencands, bool &is_inf) override;

    ModificationPtr getBrMod(BrCandPtr cand, DoubleVector &x,
                             RelaxationPtr rel, BranchDirection dir) override;

    Branches getBranches(BrCandPtr cand, DoubleVector &x, RelaxationPtr rel,
                         SolutionPoolPtr s_pool) override;

    SolveStatus presolve(PreModQ *pre_mods, bool *changed,
                         Solution **sol) override;

    bool presolveNode(RelaxationPtr rel, NodePtr node, SolutionPoolPtr s_pool,
                      ModVector &p_mods, ModVector &r_mods) override;

    std::string getName() const override;
    void writeStats(std::ostream &out) const override;

  private:
    // Per-constraint data for y = |x|
    struct AbsCons
    {
      ConstraintPtr con;         ///< Original constraint
      ConstVariablePtr iv;       ///< Input variable x
      ConstVariablePtr ov;       ///< Output variable y
      VariablePtr riv;           ///< Relaxation var for x
      VariablePtr rov;           ///< Relaxation var for y
      char sense;                ///< only 'E' is used
      ConstraintPtr secCon;      ///< Upper-side row (chord), rewritten at nodes
      // ConstraintVector linCons;  // not needed: y >= +-x are global, never modified

      AbsCons(ConstraintPtr newcon, ConstVariablePtr ivar,
              ConstVariablePtr ovar, char s)
        : con(newcon),
          iv(ivar),
          ov(ovar),
          riv(0),
          rov(0),
          sense(s),
          secCon(0)
      {
      }
    };

    typedef AbsCons *AbsConsPtr;
    typedef std::vector<AbsConsPtr> AbsConsVec;
    typedef AbsConsVec::iterator AbsConsIter;

    // Closed interval [lb, ub] used in bound propagation
    struct Interval
    {
      double lb, ub;
    };

    // All abs constraints data
    AbsConsVec consd_;

    // For printing
    static const std::string me_;

    // Stats to store separation data -- not required: no separation
    // struct SepaStats {
    //   int iters;       ///> Number of times separate called.
    //   int tangentcuts; ///> Number of total cuts added.
    //   int optcuts;     ///> Number of optional cuts added.
    //   int optrem;      ///> Number of optional cuts removed.
    //   double time;     ///> Total time used in separation
    // };

    // Presolve statistics container
    struct AbsPresolveStats
    {
      UInt iters;
      double time;
      // UInt conDel;   // not used
      UInt vBnd;
      // UInt nMods;    // not used

      AbsPresolveStats()
        : iters(0),
          time(0.0),
          vBnd(0)
      {
      }
    };

    struct BoundTighteningStats
    {
      int dlb;   ///> constraints whose x has an infinite lb
      int dub;   ///> constraints whose x has an infinite ub
      // int niters;     // not used
      // int nLP;        // not used
      // double timeLP;  // not used
    };

    BoundTighteningStats bStats_;
    AbsPresolveStats pStats_;
    // SepaStats sStats_;   // not required: no separation

    // double LBd_;   // not required: |x| has no domain restriction
    double UBd_;      ///< |bound| above this counts as infinite

    // double bTol_;  // not used
    // EnvPtr env_;   // not used
    // ProblemPtr orig_;  // not used
    // ConstraintVector optCuts_;  // not used
    // double aTol_;  // not used: no cuts
    // double rTol_;  // not used

    double eTol_;   ///< violation tolerance (feasibility, branching)
    ProblemPtr p_;
    LoggerPtr log_;
    const Timer *timer_;   ///< shared timer from Environment
    double relTime_;       ///< time in relaxInitInc + relaxNodeInc

    /**
     * Build (init = true) or update (init = false) the relaxation of one
     * constraint: secant row at every call, y >= +-x rows once at the root.
     * After branching at x = 0 the relaxation is exact.
     */
    ModificationPtr relaxAbs_(AbsCons &cd, RelaxationPtr rel, bool init);

    // y >= x and y >= -x: global and exact, added once at the root
    void addLin_(AbsCons &cd, RelaxationPtr rel);

    // Row y - m*x <= c valid on the current bounds of x. Created at the root,
    // overwritten at later nodes; a free row if no valid upper side exists.
    ModificationPtr addSecant_(AbsCons &cd, RelaxationPtr rel);

    // Violation of y = |x|; 0 if x is on one side of 0 (relaxation exact)
    double getViol_(const AbsCons &cd, const DoubleVector &x) const;

    // Bounds on y from bounds on x and vice versa. Returns true if infeasible.
    bool propAbsBnds_(AbsConsPtr cd, bool *changed, RelaxationPtr rel = nullptr,
                      ModVector *pm = nullptr, ModVector *rm = nullptr);

    // Propagate over all constraints. Returns true if infeasible.
    bool varBndsFromCons_(bool *changed);

    // Current bounds of a variable
    static Interval bounds_(VariablePtr v);

    // Intersection of two intervals (empty if lb > ub)
    static Interval intersect_(Interval a, Interval b);

    // True if v is integer, binary or implied integer/binary
    static bool integral_(VariablePtr v);

    // Tighten bounds of v to the interval a; record and apply the mods
    static void applyBnds_(VariablePtr v, ProblemPtr p, Interval a,
                           ModVector &mods, bool *changed);

    // separation: addTangent_ / addCut_ / getBrPoint_ not required
    // (relaxation is exact after branching at x = 0)
  };

  typedef AbsHandler *AbsHandlerPtr;

}  // namespace Minotaur

#endif  // MINOTAURABSHANDLER_H
