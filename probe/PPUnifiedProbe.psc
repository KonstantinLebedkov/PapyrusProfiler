Scriptname PPUnifiedProbe Hidden

Int Function Run() Global
    Int value = Branch()
    value += Branch()
    value += Leaf()
    Return value + 2
EndFunction

Int Function Branch() Global
    Int value = Leaf()
    Return value + Leaf()
EndFunction

Int Function Leaf() Global
    Return 8
EndFunction
