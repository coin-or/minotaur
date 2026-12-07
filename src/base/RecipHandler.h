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
      double lastLb;             ///< bounds of x the rows were last written with
      double lastUb;

      RecipCons(ConstraintPtr newcon, ConstVariablePtr ivar,
                ConstVariablePtr ovar)
        : con(newcon), iv(ivar), ov(ovar), riv(0), rov(0),
          secCon(0), linCons(3), lastLb(NAN), lastUb(NAN)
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
    double LBd_;    ///< |x| below this is "at the pole" (assumes |y| <= 1/LBd_)
    double UBd_;    ///< |bound| above this counts as infinite
    double tMin_;   ///< tangent points are kept in [tMin_, tMax_] (numerics)
    double tMax_;
    double eTol_;   ///< violation tolerance (feasibility, branching, cuts)
    double vTol_;   ///< lb and ub closer than this are treated as equal
    ProblemPtr p_;
    LoggerPtr log_;
    const Timer *timer_;   ///< shared timer from Environment
    double relTime_;       ///< time in relaxInitInc + relaxNodeInc
     /// Range [lo, hi] of 1/t over t in [l, u]; false if t = 0 is the only value
    bool recipRange_(double l, double u, double &lo, double &hi) const;
    // Tangent cut at the current point (if violated)
    void addCut_(VariablePtr x, VariablePtr y, double xval, double yval,
                 RelaxationPtr rel, bool &ifcuts);

    // Tangent of y = 1/x at x0 (x0 = 0: free placeholder row). Creates the
    // row if 'row' is null, otherwise overwrites it.
    ConstraintPtr addTangent_(VariablePtr x, VariablePtr y, double x0,
                              RelaxationPtr rel, ConstraintPtr row);

    // Three tangent rows over the current bounds of x
    void addLin_(RecipCons &cd, RelaxationPtr rel);

    // Chord row over the current bounds of x
    void addSecant_(RecipCons &cd, RelaxationPtr rel);

    // Branching point for x (relaxation variable)
    double getBrPoint_(VariablePtr v, double xval) const;

    // Violation of y = 1/x at the given solution vector
    double getViol_(const RecipCons &cd, const DoubleVector &x) const;

    bool isFeasible_(ConstSolutionPtr sol, RelaxationPtr relaxation,
                     bool &should_prune, double &inf_meas);

    // Build/refresh the rows of one constraint. Returns true if the node
    // is infeasible.
    bool relaxRecip_(RecipCons &cd, RelaxationPtr rel, bool init);

    // Bounds on y from bounds on x and vice versa. Returns true if infeasible.
    bool propRecipBnds_(RecipConsPtr cd, bool *changed);

    int updatePBnds_(VariablePtr p, double newlb, double newub,
                     bool *changed);

    bool varBndsFromCons_(bool *changed);
  };

}  // namespace Minotaur
#endif  // MINOTAURRECIPHANDLER_H
