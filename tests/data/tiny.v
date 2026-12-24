module tiny (input in, output out);
  wire n1;
  wire n2;
  supply1 VDD;
  INV u1 (.A(in), .Y(n1));
  INV u2 (.A(n1), .Y(n2));
  INV u3 (.A(n2), .Y(out));
endmodule
