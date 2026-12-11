///
//     Minotaur -- It's only 1/2 bull
//
//     (C)opyright 2010 - 2025 The Minotaur Team.
//

/**
 * \file RecipHandler.h
 * \brief Implement the handler for functions of type
 * y = 1/x
 * \author Neeraj Kumar, IIT Bombay
 */

#ifndef MINOTAURRECIPHANDLER_H
#define MINOTAURRECIPHANDLER_H

#include "Handler.h"
#include "Types.h"
#include <cmath>
#include "Timer.h"
namespace Minotaur {

  class LinearFunction;
  typedef LinearFunction *LinearFunctionPtr;

  class RecipHandler : public Handler {
  public:
    RecipHandler(EnvPtr env, ProblemPtr problem);
    ~RecipHandler();

    /// Register y = 1/x (equality only). The last argument is ignored and
    /// kept only so that existing callers (Transformer) compile unchanged.
    void addConstraint(ConstraintPtr newcon, ConstVariablePtr ivar,
                       ConstVariablePtr ovar, char sense = 'E');

    // base class method -- not used here
    void addConstraint(ConstraintPtr) override { assert(0); }

    void relaxInitFull(RelaxationPtr, SolutionPool *, bool *) override {}
    void relaxInitInc(RelaxationPtr rel, SolutionPool *, bool *is_inf) override;
    void relaxNodeFull(NodePtr, RelaxationPtr, bool *) override {}
    void relaxNodeInc(NodePtr node, RelaxationPtr rel,
                      bool *isInfeasible) override;

    bool isFeasible(ConstSolutionPtr sol, RelaxationPtr relaxation,
                    bool &should_prune, double &inf_meas) override;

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

    bool presolveNode(RelaxationPtr p, NodePtr node, SolutionPoolPtr s_pool,
                      ModVector &p_mods, ModVector &r_mods) override;

    std::string getName() const override;
    void writeStats(std::ostream &out) const override;

  private:
    struct RecipCons {
      ConstraintPtr con;         ///< Original constraint
      ConstVariablePtr iv;       ///< Input variable x
      ConstVariablePtr ov;       ///< Output variable y
      VariablePtr riv;           ///< Relaxation var for x
      VariablePtr rov;           ///< Relaxation var for y
      ConstraintPtr secCon;      ///< Secant (chord) row
      ConstraintVector linCons;  ///< Three tangent rows
      ConstraintVector cutRows;  ///< Reusable node-local separation rows

      RecipCons(ConstraintPtr newcon, ConstVariablePtr ivar,
                ConstVariablePtr ovar)
        : con(newcon), iv(ivar), ov(ovar), riv(0), rov(0),
          secCon(0), linCons(3)
      {
      }
    };

    typedef RecipCons *RecipConsPtr;
    typedef std::vector<RecipConsPtr> RecipConsVec;
    typedef RecipConsVec::iterator RecipConsIter;

    struct SepaStats {
      UInt iters;        ///< Number of times separate was called
      UInt tangentcuts;  ///< Number of tangent cuts added
      SepaStats() : iters(0), tangentcuts(0) {}
    };

    struct RecipPresolveStats {
      UInt iters;
      UInt vBnd;
      RecipPresolveStats() : iters(0), vBnd(0) {}
    };

    RecipConsVec consd_;
    static const std::string me_;
    RecipPresolveStats pStats_;
    SepaStats sStats_;
    double tMin_;   ///< tangent points are kept in [tMin_, tMax_] (numerics)
    double tMax_;
    double eTol_;   ///< violation tolerance (feasibility, branching, cuts)
    ProblemPtr p_;
    LoggerPtr log_;
    const Timer *timer_;   ///< shared timer from Environment
    double relTime_;       ///< time in relaxInitInc + relaxNodeInc
    bool addCut_(RecipCons &cd, double xval, double yval, RelaxationPtr rel,
                 ModVector &mods);

    // Tangent of y = 1/x at x0 (x0 = 0: free placeholder row). Creates the
    // row if 'row' is null, otherwise overwrites it.
    ConstraintPtr addTangent_(VariablePtr x, VariablePtr y, double x0,
                              RelaxationPtr rel, ConstraintPtr row, ModVector *mods = nullptr);

    // Three tangent rows over the current bounds of x
    void addLin_(RecipCons &cd, RelaxationPtr rel, ModVector *mods);

    // Chord row over the current bounds of x
    void addSecant_(RecipCons &cd, RelaxationPtr rel, ModVector *mods);

    // Branching point for x (relaxation variable)
    double getBrPoint_(VariablePtr v, double xval) const;

    // Violation of y = 1/x at the given solution vector
    double getViol_(const RecipCons &cd, const DoubleVector &x) const;

    bool isFeasible_(ConstSolutionPtr sol, RelaxationPtr relaxation,
                     bool &should_prune, double &inf_meas);

    // Build/refresh the rows of one constraint. Returns true if the node
    // is infeasible.
    bool relaxRecip_(RecipCons &cd, RelaxationPtr rel, bool init, ModVector *mods = nullptr);

    // Bounds on y from bounds on x and vice versa. Returns true if infeasible.
    bool propRecipBnds_(RecipConsPtr cd, bool *changed, RelaxationPtr rel = nullptr,
                        ModVector *pm = nullptr, ModVector *rm = nullptr);

    bool varBndsFromCons_(bool *changed);

    bool isInt_(VariablePtr v) const;

    // Round [lb, ub] inward if v is integer-typed (within eTol_).
    void roundIntBnds_(VariablePtr v, double &lb, double &ub);

    // Apply [lb, ub] to v in problem/relaxation p as VarBoundMods.
    void applyNodeBnds_(VariablePtr v, ProblemPtr p, double lb, double ub,
                        ModVector &mods, bool *changed);

    // Outward-rounded image [rlb, rub] of 1/x over x in [lb, ub], lb >= 0.
    void recipBnds_(double lb, double ub, double &rlb, double &rub) const;

    // Scaled tangent a*x + b*y (>= / <=) rhs at x0. False if x0 is unusable.
    bool tangentAt_(double x0, double &a, double &b, double &rhs) const;

    // Create the row if null, otherwise update it only if it changed.
    ConstraintPtr setRow_(RelaxationPtr rel, ConstraintPtr row, VariablePtr x,
                          VariablePtr y, LinearFunctionPtr lf, double lb,
                          double ub, ModVector *mods);
  };

}  // namespace Minotaur
#endif  // MINOTAURRECIPHANDLER_H
