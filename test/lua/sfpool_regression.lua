print '= SFPOOL REGRESSION'

for i = 1, 256 do
   local small = OCTET.from_string(string.rep('S', 64))
   local large = OCTET.from_string(string.rep('L', 1024))

   assert(#small == 64, 'small octet size mismatch at iteration ' .. i)
   assert(#large == 1024, 'large octet size mismatch at iteration ' .. i)
   if native_allocation_probe then
      native_allocation_probe(small, large)
   end

   small = nil
   large = nil
   collectgarbage('collect')
end

local low = OCTET.from_hex('aa')
local high = OCTET.from_hex('bbcc')
assert(low:and_grow(high):hex() == '0088')
assert(low:or_grow(high):hex() == 'bbee')

print 'sfpool regression ok'
