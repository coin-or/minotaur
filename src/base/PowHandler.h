//
//     Minotaur -- It's only 1/2 bull
//
//     (C)opyright 2010 - 2025 The Minotaur Team.
//

/**
 * \file PowHandler.h
 * \brief Implement the handler for functions of type y = x^k, k = p/q.
 * \author Neeraj Kumar, IIT Bombay
 */

#ifndef MINOTAURPOWHANDLER_H
#define MINOTAURPOWHANDLER_H

#include <cassert>
#include <cmath>
#include "Handler.h"
#include "Types.h"

namespace Minotaur {

  class Function;
  class LinearFunction;
  class Timer;
  typedef LinearFunction *LinearFunctionPtr;


  class PowHandler : public Handler {

  public:
    // Constructor
    PowHandler(EnvPtr env, ProblemPtr problem);
    // Destructor
    ~PowHandler();

    /**
     * Register a power constraint with the handler.
     * ivar: input variable x
     * ovar: output variable y
     * degree: exponent k of y = x^k (any real except 0)
     * sense: only 'E' (y = x^k) is supported
     */
    void addConstraint(ConstraintPtr newcon, ConstVariablePtr ivar,
                       ConstVariablePtr ovar, double degree, char sense = 'E');

    // base class method - not used here
    void addConstraint(ConstraintPtr) override { assert(0); }

    // Full relaxation (unused)
    void relaxInitFull(RelaxationPtr, SolutionPool *, bool *) override {}

    // Create initial relaxation at root
    void relaxInitInc(RelaxationPtr rel, SolutionPool *, bool *is_inf) override;

    bool isFeasible(ConstSolutionPtr sol, RelaxationPtr relaxation,
                    bool &should_prune, double &inf_meas) override;

    // Separation: tangents, only for functions that have a single curvature
    // on their whole domain (a tangent is then valid at every node)
    void separate(ConstSolutionPtr sol, NodePtr node, RelaxationPtr rel,
                  CutManager *cutman, SolutionPoolPtr s_pool,
                  ModVector &p_mods, ModVector &r_mods, bool *sol_found,
                  SeparationStatus *status) override;

    // Full relaxation at a node (unused)
    void relaxNodeFull(NodePtr, RelaxationPtr, bool *) override {}

    // Incremental relaxation at a node.
    void relaxNodeInc(NodePtr node, RelaxationPtr rel, bool *isInfeasible) override;

    // Branching candidates.
    void getBranchingCandidates(RelaxationPtr rel, const DoubleVector &x,
                                ModVector &mods, BrVarCandSet &cands,
                                BrCandVector &gencands, bool &is_inf) override;

    // Branch modification for a variable.
    ModificationPtr getBrMod(BrCandPtr cand, DoubleVector &x,
                             RelaxationPtr rel, BranchDirection dir) override;

    // Generate branches.
    Branches getBranches(BrCandPtr cand, DoubleVector &x, RelaxationPtr rel,
                         SolutionPoolPtr s_pool) override;

    // Top-level presolve.
    SolveStatus presolve(PreModQ *pre_mods, bool *changed, Solution **sol) override;

    // Node-level presolve.
    bool presolveNode(RelaxationPtr p, NodePtr node, SolutionPoolPtr s_pool,
                      ModVector &p_mods, ModVector &r_mods) override;

    // Name of the handler.
    std::string getName() const override;

    // Stats
    void writeStats(std::ostream &out) const override;


  private:

    // For x < 0, an odd power keeps the sign and an even power uses |x|.
    // RootPower uses x >= 0 (x > 0 for a negative exponent). It covers
    // even denominators and exponents with no small rational match.
    enum PowType { EvenPower, OddPower, RootPower };

    // LowerRow means y >= slope*x + intercept. UpperRow means y <= it.
    enum RowSide { LowerRow, UpperRow, EqualRow, FreeRow };

    // Rows of the relaxation owned by one constraint (slot 0: secant/chord,
    // slots 1-3: tangents, or the lines of an inflection/cusp envelope)
    static const size_t nRows_ = 4;

    // Per-constraint data for power constraints
    struct PowCons
    {
      ConstraintPtr con_;         ///< Original constraint
      ConstVariablePtr iv_;       ///< Input variable x
      ConstVariablePtr ov_;       ///< Output variable y
      VariablePtr riv_;           ///< Relaxation var for x
      VariablePtr rov_;           ///< Relaxation var for y
      double k_;                  ///< exponent
      PowType type_;              ///< see PowType
      bool globTan_;              ///< f is convex (or concave) on its whole domain
      double ratio_;              ///< root in (0,1) used by the envelope lines
      ConstraintPtr rows_[nRows_]; ///< relaxation rows, 0 if not created
      PowCons(ConstraintPtr newcon, ConstVariablePtr ivar,
              ConstVariablePtr ovar, double degree)
        : con_(newcon),
          iv_(ivar),
          ov_(ovar),
          riv_(0),
          rov_(0),
          k_(degree),
          type_(RootPower),
          globTan_(false),
          ratio_(0.0)
      {
        for (size_t i = 0; i < nRows_; ++i) {
          rows_[i] = 0;
        }
      }
    };

    typedef PowCons *PowConsPtr;
    typedef std::vector<PowConsPtr> PowConsVec;

    // All power constraints data
    PowConsVec consd_;

    // For printing
    static const std::string me_;

    // Stats to store separation data
    struct SepaStats {
      int iters_;       ///<  Number of times separate called.
      int tanCuts_; ///<  Number of total cuts added.
      double time_;     ///<  Total time used in separation
    };

    // Presolve statistics container
    struct PowPresolveStats
    {
      UInt iters_;
      double time_;
      UInt vBnd_;

      PowPresolveStats()
        : iters_(0),
          time_(0.0),
          vBnd_(0)
      {
      }
    };

    struct BoundTighteningStats
    {
      int dlb_;   ///<  constraints where LBd_ replaced the lb of x
      int dub_;   ///<  constraints where UBd_ replaced the ub of x
    };

    BoundTighteningStats bStats_;
    PowPresolveStats pStats_;
    SepaStats sStats_;

    // Default bounds: x is assumed to lie in [LBd_, UBd_]. A bound at one
    // of these values is treated as "infinite" when building rows.
    double LBd_;
    double UBd_;

    double bTol_;   // integer-bound snapping tolerance
    double aTol_;   // separation tolerance
    double fTol_;   // feasibility / branching tolerance
    double zTol_;   // x = 0 guard: |x| >= zTol_ for k < 0, slope guard for 0 < k < 1

    // Problem pointer to the transformed problem
    ProblemPtr p_;

    // Logger
    LoggerPtr log_;
    const Timer *timer_;   ///< shared timer from Environment
    double relTime_;       ///< time in relaxInitInc + relaxNodeInc


    // x is at a default bound, i.e. unbounded for practical purposes
    bool isDefBnd_(double x) const { return x <= LBd_ || x >= UBd_; }

    // f(x) and f'(x) for x^k with the sign convention of PowType
    double value_(const PowCons &cd, double x) const;
    double slope_(const PowCons &cd, double x) const;

    /**
     * Write the row  y - m x >= c (ge), <= c (le), both (fixed), or free.
     * slot >= 0: create or overwrite rows[slot]; slot < 0: always a new row
     * (separation). Returns false (row freed / not added) if m or c is not
     * a usable number.
     */
    bool setRow_(PowCons &cd, RelaxationPtr rel, int slot, double m, double c,
                 RowSide side, ModVector *mods = nullptr);

    /**
     * Build (init = true) or update (init = false) the relaxation of a
     * single power constraint. Called from relaxInitInc() and relaxNodeInc().
     */
    void relaxPow_(PowCons &cd, RelaxationPtr rel, bool init, ModVector *mods = nullptr);

    // chord of f on [l,u] (slot 0): over-estimator if convex, else under
    void addSecant_(PowCons &cd, RelaxationPtr rel, double l, double u,
                    bool convex, ModVector *mods = nullptr);

    // three tangents (slots 1-3) at the end points and at the point where
    // the end tangents meet
    void addLin_(PowCons &cd, RelaxationPtr rel, double l, double u,
                 bool convex, ModVector *mods = nullptr);

    // box contains 0 and f changes curvature there (odd, even k<1): the
    // convex/concave envelope is built from chords through (0,0) or from
    // chords tangent to the curve
    void addMixed_(PowCons &cd, RelaxationPtr rel, double l, double u, ModVector *mods = nullptr);

    // separating: tangent at the LP point, only if globTan_
    void addCut_(PowCons &cd, double xval, double yval, RelaxationPtr rel,
                 bool &ifcuts);

    // returns the violation of y = x^k at the solution x
    double getViol_(const PowCons &cd, const double *x) const;

    // New upper bound (down branch) and lower bound (up branch) of x
    void getBrBnds_(VariablePtr v, double xval, double &dn, double &up) const;

    // derive bounds on y from bounds on x and on x from bounds on y
    bool propPowBnds_(PowConsPtr cd, bool *changed, RelaxationPtr rel = nullptr,
                      ModVector *pmods = nullptr, ModVector *rmods = nullptr);

    /// Update problem bounds
    int updatePBnds_(VariablePtr p, double newlb, double newub,
                     bool *changed);

    // Domain of x (x >= 0 for q even, |x| >= zTol_ for k < 0) and default
    // bounds LBd_/UBd_ where the bound is not given. True if infeasible.
    bool addDefaultPowBounds_(PowConsPtr cd, bool *changed);

    // Propagate over all constraints. Returns true if infeasible.
    bool varBndsFromCons_(bool *changed);

    // Root in (0,1) of the envelope equation of an odd / even power.
    double rootInUnit_(double k, bool oddPower) const;

    // Outward-rounded image [rlb, rub] of [lb, ub] (magnitudes) under t -> t^k.
    void powRange_(double lb, double ub, long double k, double &rlb,
                   double &rub) const;

    // Round [lb, ub] inward if v is integer-typed (within bTol_).
    void roundIntBnds_(VariablePtr v, double &lb, double &ub) const;

    // Apply [lb, ub] to v in problem/relaxation p as VarBoundMods.
    void applyNodeBnds_(VariablePtr v, ProblemPtr p, double lb, double ub,
                        ModVector &mods, bool *changed);
  };

}  // namespace Minotaur

#endif  // MINOTAURPOWHANDLER_H
