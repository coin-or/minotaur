//
//     Minotaur -- It's only 1/2 bull
//
//     (C)opyright 2010 - 2025 The Minotaur Team.
//

/**
 * \file LogHandler.h
 * \brief Implement the handler for functions of type
 * y=log(x).
 * \author Neeraj Kumar, IIT Bombay
 */

//y=log(x) and log constraint have same meaning
#ifndef MINOTAURLOGHANDLER_H
#define MINOTAURLOGHANDLER_H

#include <cmath>
#include "Handler.h"
#include "Types.h"

namespace Minotaur {

  class Function;
  class LinearFunction;
  class Timer;
  // class Engine;                      // not used
  // class Objective;                   // not used
  // class Problem;                     // not used
  typedef LinearFunction *LinearFunctionPtr;
  // typedef Objective *ObjectivePtr;   // not used


  class LogHandler : public Handler {

  public:
    // Constructor
    LogHandler(EnvPtr env, ProblemPtr problem);
    // LogHandler(EnvPtr env, ProblemPtr problem, ProblemPtr orig_);  // never defined
    // Destructor
    ~LogHandler();

    /**
     * Register a log constraint with the handler.
     * ivar: input variable x
     * ovar: output variable y
     * sense: only 'E' (y = log(x)) is supported
     */
    void addConstraint(ConstraintPtr newcon, ConstVariablePtr ivar,
                       ConstVariablePtr ovar, char sense = 'E');

    // base class method—not used here
    void addConstraint(ConstraintPtr) override { assert(0); }

    // Full relaxation (unused)
    void relaxInitFull(RelaxationPtr, SolutionPool *, bool *) override {}

    // Create initial relaxation at root and then updation
    void relaxInitInc(RelaxationPtr rel, SolutionPool *, bool *is_inf) override;

    //Base Class method
    bool isFeasible(ConstSolutionPtr sol, RelaxationPtr relaxation,
                    bool &should_prune, double &inf_meas) override;

    // Separation (cuts) -cutmanager not implemented
    void separate(ConstSolutionPtr sol, NodePtr node, RelaxationPtr rel,
                  CutManager *cutman, SolutionPoolPtr s_pool,
                  ModVector &p_mods, ModVector &r_mods, bool *sol_found,
                  SeparationStatus *status) override;

    // Full relaxation at a node (unused for LogHandler)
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

    // Per-constraint data for log constraints
    struct LogCons
    {
      ConstraintPtr con;         ///< Original constraint
      ConstVariablePtr iv;       ///< Input variable x
      ConstVariablePtr ov;       ///< Output variable y
      VariablePtr riv;           ///< Relaxation var for x
      VariablePtr rov;           ///< Relaxation var for y
      char sense;                ///< only 'E' is used
      ConstraintPtr secCon;      ///< Secant constraint
      // ConstraintVector linCons;  // not needed: tangents are never modified
      double lastLb;             ///< bounds of x the secant was last built with
      double lastUb;
      LogCons(ConstraintPtr newcon, ConstVariablePtr ivar,
              ConstVariablePtr ovar, char s)
        : con(newcon),
          iv(ivar),
          ov(ovar),
          riv(0),
          rov(0),
          sense(s),
          secCon(0),
          // linCons(),
          lastLb(NAN),
          lastUb(NAN)
      {
      }
    };

    typedef LogCons *LogConsPtr;
    typedef std::vector<LogConsPtr> LogConsVec;
    typedef LogConsVec::iterator LogConsIter;

    // All log constraints data
    LogConsVec consd_;

    // For printing
    static const std::string me_;

    //Stats to store separation data
    struct SepaStats {
      int iters;       ///> Number of times separate called.
      int tangentcuts; ///> Number of total cuts added.
      double time;     ///> Total time used in separation
    };

    // Presolve statistics container
    struct LogPresolveStats
    {
      UInt iters;
      double time;
      UInt vBnd;

      LogPresolveStats()
        : iters(0),
          time(0.0),
          vBnd(0)
      {
      }
    };

    struct BoundTighteningStats
    {
      int dlb;   ///> constraints where LBd_ replaced the lb of x
      int dub;   ///> constraints where UBd_ replaced the ub of x
      // int niters;     // not used
      // int nLP;        // not used
      // double timeLP;  // not used
    };

    BoundTighteningStats bStats_;
    LogPresolveStats pStats_;
    SepaStats sStats_;

    // Domain guards: x is assumed to lie in [LBd_, UBd_]
    double LBd_;
    double UBd_;

    double bTol_;              // Tolerance for bound update (secant and presolve bound update)
    // EnvPtr env_;               // not used
    // ProblemPtr orig_;          // not used
    // ConstraintVector optCuts_; // not used

    // Absolute feasibility tolerance (separation)
    double aTol_;

     //double rTol_;              // not used

    // Tolerances for log constraints (feasibility, branching)
    double fTol_;

    // Tolerance for when lower and upper bounds are considered equal
    double vTol_;

    // Problem pointer to the transformed problem
    ProblemPtr p_;

    // Logger
    LoggerPtr log_;
    const Timer *timer_;   ///< shared timer from Environment
    double relTime_;       ///< time in relaxInitInc + relaxNodeInc

    // Temporary vectors for evaluations -- not used
    // DoubleVector tmpX_;
    // DoubleVector grad_;


    // separating: tangent at the LP point if it is above log(x)
    void addCut_(VariablePtr x, VariablePtr y, double xval, double yval,
                 RelaxationPtr rel, bool &ifcuts);

     // Add default bounds LBd_/UBd_ for x in y=log(x) where the lb/ub is not
    // given. Called from varBndsFromCons_(). Returns true if infeasible.
    bool addDefaultLogBounds_(LogConsPtr lcd, bool *changed);
 
    /**
     * Add a linearization (tangent) for y = log(x) at x0
     */
    ConstraintPtr addTangent_(VariablePtr, VariablePtr, double, RelaxationPtr);

    // Points at which linearisation is done
    void addLin_(LogCons &cd, RelaxationPtr rel);

    /**
     * Add or update the secant inequality for y = log(x).
     * Called from relaxLog_(): created at the root, rewritten at later nodes.
     * Row: y >= m*x + b with m = (log(u)-log(l))/(u-l), b = log(l) - m*l,
     * where l and u are lower and upper bound of x.
     */
    void addSecant_(LogCons &cd, RelaxationPtr rel);

    // generating secant is done in addSecant_()
    // LinearFunctionPtr getLogSec_(VariablePtr x, VariablePtr y, double lb,
    //                              double ub, double &rhs);

    // returns the violation for function y=log(x) and takes input solution vector
    double getViol_(const LogCons &cd, const DoubleVector &x) const;

    // Branching point: LP value pushed 10% inside the (clamped) bounds
    double getBrPoint_(VariablePtr v, double xval) const;

    // Check feasibility.
    bool isFeasible_(ConstSolutionPtr sol, RelaxationPtr relaxation,
                     bool &should_prune, double &inf_meas);

    /**
     * Build (init = true) or update (init = false) the relaxation of a
     * single log constraint. Called from relaxInitInc() and relaxNodeInc().
     */
    void relaxLog_(LogCons &cd, RelaxationPtr rel, bool init);

    // For a given y = log(x) constraint,
    // derive bounds on y from bounds on x. Also derive bounds on x from bounds
    // on y.
    bool propLogBnds_(LogConsPtr lcd, bool *changed);

    // updateRelax_ is replaced by relaxLog_()
    // void updateRelax_(LogCons &cd, RelaxationPtr rel, DoubleVector &tmpX,
    //                   DoubleVector &grad, ModVector &mods);

    /// Update problem bounds
    int updatePBnds_(VariablePtr p, double newlb, double newub,
                     bool *changed);

    // Propagate over all constraints. Returns true if infeasible.
    bool varBndsFromCons_(bool *changed);
  };

}  // namespace Minotaur

#endif  // MINOTAURLOGHANDLER_H
